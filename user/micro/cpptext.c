// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 8: std::format, chrono, random numbers, regular expressions, files, names of types and functions on
// bits. Random numbers are made in the same steps as in libstdc++, so that a program with a fixed seed prints the same.
#include "cpp.h"
#include "regex.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

typedef unsigned __int128 u128;
typedef __int128 i128;
#define IS(v, r) ((v).t == T_NAT && (v).na->type == (r))
#define NUL      ((val){ .t = T_PTR, .k = AT_SLOT })
#define TY0(s)   lib_type(0, s, NULL, 0)
static struct type *targ_of(struct type *t, int i) { return i < t->narg ? t->arg[i] : NULL; }

static val nat_val(int type, struct type *ty, val a) {
    struct nat *n = nat_new(type);
    n->ty = ty, n->a = a;
    return vobj(T_NAT, n);
}

static val lib_class(const char *name, val *a, int n)  // an object of a class of the prelude

{
    struct dcl *d = find_in(cpp_std, intern(name, (int)strlen(name)));
    if (!d || !d->c) bad_type("std::%s is not known", name);
    return cpp_make(d->c->self, NULL, a, n, true);
}

static val errc(int e) {
    struct dcl *d = find_in(cpp_std, intern("errc", 4));
    val v = vint(e);
    v.x = d && d->c ? (u16)(d->c->id + 1) : 0;
    return v;
}

val put_back_text(val dst, const char *s, u64 n, bool zero);
val text_call(int id, int space, val *a, int n, struct node *site, bool *ok), text_begin(val v, bool end);
int text_cmp(val a, val b);

// ---- the names of types, as typeid(x).name() gives them -----------------------------------------
static struct str *subs[64];
static int nsubs;
static bool sub(struct str *o, struct str *key)  // seen before: S_, S0_ …

{
    for (int i = 0; i < nsubs; i++)
        if (!strcmp(subs[i]->s, key->s)) {
            if (!i) str_add(o, "S_", 2);
            else str_fmt(o, "S%c_", i <= 10 ? '0' + i - 1 : 'A' + i - 11);
            return true;
        }
    return false;
}

static void keep(struct str *key) {
    if (nsubs < 64) subs[nsubs++] = key;
}

static void m_type(struct str *o, struct type *t, bool plain);

static void m_args(struct str *o, struct type **a, int n, bool plain, bool pack) {
    str_add(o, pack ? "IJ" : "I", pack ? 2 : 1);
    for (int i = 0; i < n; i++) m_type(o, a[i], plain);
    str_add(o, pack ? "EE" : "E", pack ? 2 : 1);
}

static void m_part(struct str *o, const char *text, bool plain)  // a name that can come again

{
    struct str *k = str_new(text, (int)strlen(text));
    if (!plain && sub(o, k)) return;
    str_add(o, text, (int)strlen(text));
    if (!plain) keep(k);
}

static struct type *num_as(struct type *t, int tag)  // a number as argument has the type of its parameter

{
    if (!t || t->k != TY_NUM || t->c || t->tag == tag) return t;
    struct type *r = mem(sizeof *r);
    *r = *t, r->tag = (u8)tag, r->hash = 0;
    return r;
}

static void m_name(struct str *o, struct type *t, bool plain) {
    struct type *a = targ_of(t, 0), *b = targ_of(t, 1), *l[6];
    char s[200];
    int n = t->narg;
    for (int i = 0; i < n && i < 6; i++) l[i] = t->arg[i];
    if (!t->c) {
        int id = t->name->id;
        if (id == N_string || id == N_list || id == N_forward_list) {
            bool str = id == N_string;
            str_add(o, "N", 1);
            snprintf(s, sizeof s, "St7__cxx11%s", str ? "12basic_string" : id == N_list ? "4list" : "12forward_list");
            struct str *k = str_new(s, (int)strlen(s));
            if (plain || !sub(o, k)) {
                m_part(o, "St7__cxx11", plain);
                str_add(o, s + 10, (int)strlen(s) - 10);
                if (!plain) keep(k);
            }
            l[0] = str ? prim(T_CHAR) : a,
            l[1] = str ? lib_type(0, "char_traits", l, 1) : lib_type(0, "allocator", l, 1);
            if (str) l[2] = lib_type(0, "allocator", l, 1);
            m_args(o, l, str ? 3 : 2, plain, false);
            str_add(o, "E", 1);
            return;
        }
        switch (id) {  // arguments that nobody writes
        case N_array:
        case N_bitset: l[n - 1] = num_as(l[n - 1], T_U64); break;
        case N_vector:
        case N_deque:
            if (n == 1) l[n++] = lib_type(0, "allocator", &a, 1);
            break;
        case N_set:
        case N_multiset:
            if (n == 1) l[n++] = lib_type(0, "less", &a, 1), l[n++] = lib_type(0, "allocator", &a, 1);
            break;
        case N_unique_ptr:
            if (n == 1) l[n++] = lib_type(0, "default_delete", &a, 1);
            break;
        case N_unordered_set:
            if (n == 1)
                l[n++] = lib_type(0, "hash", &a, 1), l[n++] = lib_type(0, "equal_to", &a, 1),
                l[n++] = lib_type(0, "allocator", &a, 1);
            break;
        case N_stack:
        case N_queue:
            if (n == 1) l[n++] = lib_type(0, "deque", &a, 1);
            break;
        case N_priority_queue:
            if (n == 1) l[n++] = lib_type(0, "vector", &a, 1), l[n++] = lib_type(0, "less", &a, 1);
            break;
        case N_map:
        case N_multimap:
        case N_unordered_map:
        case N_unordered_multimap:
            if (n == 2) {
                // (the const stays)
                struct type *p = mk_name(intern("pair", 4), NULL, (struct type *[]){ mk_const(a), b }, 2);
                if (id == N_map || id == N_multimap) l[n++] = lib_type(0, "less", &a, 1);
                else l[n++] = lib_type(0, "hash", &a, 1), l[n++] = lib_type(0, "equal_to", &a, 1);
                l[n++] = mk_name(intern("allocator", 9), NULL, &p, 1);
            }
            break;
        }
        if (id == N_allocator) str_add(o, "Sa", 2);
        else {
            snprintf(s, sizeof s, "St%d%s", id == N_string_view ? 17 : t->name->len,
                id == N_string_view ? "basic_string_view" : t->name->s);
            if (id == N_string_view) l[0] = prim(T_CHAR), l[1] = lib_type(0, "char_traits", l, 1), n = 2;
            if (n) m_part(o, s, plain);
            else str_add(o, s, (int)strlen(s));
        }
        if (n) m_args(o, l, n, plain, id == N_tuple || id == N_variant);
        return;
    }
    struct cls *up[16], *c = t->c;
    int k = 0, from[16], at = CC(c)->nown;  // the arguments of the classes around stand behind the own ones
    if (c->id < 0) return;
    for (struct cls *p = c->outer; p && p != cpp_global && k < 16; p = p->outer)
        if (p->name->len) from[k] = at, at += CC(p)->nown, up[k++] = p;
    if (n == at) n = CC(c)->nown;
    else at = 0;
    struct type **args = mem((t->narg + 1) * sizeof *args);
    for (int i = 0; i < t->narg; i++)
        args[i] =
            i < c->ntp && c->tp[i].ty && c->tp[i].ty->k == TY_PRIM ? num_as(t->arg[i], c->tp[i].ty->tag) : t->arg[i];
    struct str *key = str_room(60);
    bool std = k && up[k - 1] == cpp_std, nested = k > (std ? 1 : 0);
    if (std) k--;
    if (nested) str_add(o, "N", 1);
    if (std) str_add(key, "St", 2);
    struct str *line = str_room(60);  // N 1N 1Q …: the longest part that was there before is replaced
    if (std) str_add(line, "St", 2);
    while (k--) {
        str_fmt(key, "%d%s", up[k]->name->len, up[k]->name->s);
        struct str *hit = str_room(8);
        if (!plain && sub(hit, key)) line->len = 0, str_add(line, hit->s, (int)hit->len);
        else {
            str_fmt(line, "%d%s", up[k]->name->len, up[k]->name->s);
            if (!plain) keep(str_new(key->s, (int)key->len));
        }
        if (at && CC(up[k])->nown) {
            m_args(key, args + from[k], CC(up[k])->nown, true, false);
            hit = str_room(8);
            if (!plain && sub(hit, key)) line->len = 0, str_add(line, hit->s, (int)hit->len);
            else {
                m_args(line, args + from[k], CC(up[k])->nown, plain, false);
                if (!plain) keep(str_new(key->s, (int)key->len));
            }
        }
    }
    const char *name = c->unnamed ? "Ut_" : c->name->s;
    str_fmt(key, "%d%s", (int)strlen(name), name);
    if (n) {
        struct str *hit = str_room(8);
        if (!plain && sub(hit, key)) line->len = 0, str_add(line, hit->s, (int)hit->len);
        else {
            str_fmt(line, "%d%s", (int)strlen(name), name);
            if (!plain) keep(str_new(key->s, (int)key->len));
        }
    } else str_fmt(line, "%d%s", (int)strlen(name), name);
    str_add(o, line->s, (int)line->len);
    if (n) m_args(o, args, n, plain, false);
    if (nested) str_add(o, "E", 1);
}

static void m_type(struct str *o, struct type *t, bool plain) {
    static const char letters[] = { [T_BOOL] = 'b',
        [T_CHAR] = 'c',
        [T_I8] = 'a',
        [T_I16] = 's',
        [T_I32] = 'i',
        [T_I64] = 'l',
        [T_U8] = 'h',
        [T_U16] = 't',
        [T_U32] = 'j',
        [T_U64] = 'm',
        [T_F32] = 'f',
        [T_F64] = 'd' };
    if (t->mut) {
        struct type u = *t;
        u.mut = 0;
        struct str *key = str_new("K", 1);
        m_type(key, &u, true);
        if (!plain && sub(o, key)) return;
        str_add(o, "K", 1);
        m_type(o, &u, plain);
        if (!plain) keep(key);
        return;
    }
    if (t->k == TY_PRIM) {
        str_add(o, letters + t->tag, 1);
        return;
    }
    if (t->k == TY_VOID) {
        str_add(o, "v", 1);
        return;
    }
    if (t->k == TY_NUM) {
        val v = num_val(t);
        str_fmt(
            o, "L%c%s%lldE", v.t < (int)sizeof letters ? letters[v.t] : 'i', v.i < 0 ? "n" : "", (long long)llabs(v.i));
        return;
    }
    if (t->k == TY_TUPLE) {
        str_add(o, "J", 1);
        for (int i = 0; i < t->narg; i++) m_type(o, t->arg[i], plain);
        str_add(o, "E", 1);
        return;
    }
    if (t->k == TY_NAME && !t->c && t->name->id == N_nullptr_t) {
        str_add(o, "Dn", 2);
        return;
    }
    struct str *key = NULL;
    if (!plain) {
        key = str_room(60);
        m_type(key, t, true);
        if (sub(o, key)) return;
    }
    switch (t->k) {
    case TY_PTR: str_add(o, "P", 1), m_type(o, t->arg[0], plain); break;
    case TY_REF: str_add(o, t->rval ? "O" : "R", 1), m_type(o, t->arg[0], plain); break;
    case TY_ARR: str_fmt(o, "A%lld_", (long long)t->num), m_type(o, t->arg[0], plain); break;
    case TY_FN:
        if (t->num) {
            str_fmt(o, "Z4mainEUl");
            for (int i = 1; i < t->narg; i++) m_type(o, t->arg[i], plain);
            if (t->narg < 2) str_add(o, "v", 1);
            str_add(o, "E_", 2);
            break;
        }
        str_add(o, "F", 1);
        for (int i = 0; i < t->narg; i++) m_type(o, t->arg[i], plain);
        if (t->narg == 1) str_add(o, "v", 1);
        str_add(o, "E", 1);
        break;
    case TY_NAME: m_name(o, t, plain); break;
    default: str_add(o, "Da", 2);
    }
    if (!plain) keep(key);
}

const char *mangled(struct type *t) {
    struct str *o = str_room(40);
    nsubs = 0;
    m_type(o, t, false);
    return o->s;
}

val type_info(struct type *t) {
    val v = nat_val(R_TYPE, TY0("type_info"), NILV);
    t = bare_type(t);
    if (t->mut) {
        struct type *u = mem(sizeof *u);
        *u = *t, u->mut = 0, u->hash = 0, t = u;
    }
    v.na->p = t;
    return v;
}

// ---- lengths of time ----------------------------------------------------------------------------
static i64 gcd(i64 a, i64 b) {
    while (b) {
        i64 t = a % b;
        a = b, b = t;
    }
    return a < 0 ? -a : a;
}

static void period(struct type *t, i64 *n, i64 *d) {
    struct type *r = targ_of(t, 1);
    *n = *d = 1;
    if (!r) return;
    if (r->narg) *n = r->arg[0]->num;
    if (r->narg > 1) *d = r->arg[1]->num;
    i64 g = gcd(*n, *d);
    *n /= g, *d /= g;
}

static struct type *dur_type(struct type *rep, i64 n, i64 d) {
    struct type *r = lib_type(0, "ratio", (struct type *[]){ mk_num(vlong(n)), mk_num(vlong(d)) }, 2);
    return lib_type(0, "duration", (struct type *[]){ rep, r }, 2);
}

static bool flt_rep(struct type *t) { return t->narg && t->arg[0]->k == TY_PRIM && t->arg[0]->tag >= T_F32; }

val dur_new(struct type *t, val count) {
    val r = nat_val(R_DUR, t, NILV);
    count = follow(count);
    if (flt_rep(t)) r.na->x = to_d(count);
    else r.na->i = to_i(cast_num(count, t->narg && t->arg[0]->k == TY_PRIM ? t->arg[0]->tag : T_I64));
    return r;
}

static val count_of(struct nat *d) {
    struct type *r = targ_of(d->ty, 0);
    int tag = r && r->k == TY_PRIM ? r->tag : T_I64;
    return tag >= T_F32 ? (val){ .t = (u8)tag, .d = d->x } : mk(tag, d->i);
}

struct type *common_duration(struct type *a, struct type *b) {
    i64 n1, d1, n2, d2;
    period(a, &n1, &d1), period(b, &n2, &d2);
    int ta = a->narg ? a->arg[0]->tag : T_I64, tb = b->narg ? b->arg[0]->tag : T_I64;
    val v = arith(E_ADD, mk(ta >= T_F32 ? T_F64 : ta, 0), mk(tb >= T_F32 ? T_F64 : tb, 0));
    return dur_type(prim(ta >= T_F32 || tb >= T_F32 ? T_F64 : v.t), gcd(n1, n2), d1 / gcd(d1, d2) * d2);
}

static val dur_cast(struct nat *v, struct type *to) {
    i64 n1, d1, n2, d2;
    period(v->ty, &n1, &d1), period(to, &n2, &d2);
    i64 g = gcd(n1, n2), h = gcd(d1, d2);
    i64 num = (n1 / g) * (d2 / h), den = (d1 / h) * (n2 / g);
    if (flt_rep(v->ty) || flt_rep(to)) {
        double c = flt_rep(v->ty) ? v->x : (double)v->i;
        c = den == 1 ? c * (double)num : num == 1 ? c / (double)den : c * (double)num / (double)den;
        return dur_new(to, vdbl(c));
    }
    return dur_new(to, vlong((i64)((i128)v->i * num / den)));
}

i64 dur_ns(val d) {
    static struct type *ns;
    if (!ns) ns = dur_type(prim(T_I64), 1, 1000000000);
    if (!IS(d, R_DUR)) bad_type("a std::chrono::duration is needed here, not '%s'", type_str(cpp_type_of(d)));
    return dur_cast(d.na, ns).na->i;
}

static i64 clock_ns(bool steady) {
    struct timespec t;
    clock_gettime(steady ? CLOCK_MONOTONIC : CLOCK_REALTIME, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}

static val time_new(struct type *clock, val d) {
    return nat_val(R_TIME, lib_type(0, "time_point", (struct type *[]){ clock, d.na->ty }, 2), d);
}

static bool is_steady(struct type *t) { return targ_of(t, 0) && is_a(targ_of(t, 0), N_steady_clock); }
i64 time_left(val t)  // until this point of time

{
    if (!IS(t, R_TIME)) bad_type("a std::chrono::time_point is needed here, not '%s'", type_str(cpp_type_of(t)));
    return dur_ns(t.na->a) - clock_ns(is_steady(t.na->ty));
}

static void shortest_text(struct str *o, double x, bool f32, bool upper);
static void count_text(struct str *o, val v, bool cout)  // the number of a duration

{
    if (!IS_FLT(v)) str_fmt(o, "%lld", (long long)to_i(v));
    else if (cout) double_text(o, v.d, 6, 0, false, false);
    else shortest_text(o, v.d, v.t == T_F32, false);
}

static const char *unit(struct type *t, char *b) {
    static const struct {
        i64 n, d;
        const char *s;
    } l[] = { { 1, 1000000000, "ns" }, { 1, 1000000, "us" }, { 1, 1000, "ms" }, { 1, 100, "cs" }, { 1, 10, "ds" },
        { 1, 1, "s" }, { 10, 1, "das" }, { 100, 1, "hs" }, { 1000, 1, "ks" }, { 60, 1, "min" }, { 3600, 1, "h" },
        { 86400, 1, "d" } };
    i64 n, d;
    period(t, &n, &d);
    for (int i = 0; i < LEN(l); i++)
        if (l[i].n == n && l[i].d == d) return l[i].s;
    if (d == 1) sprintf(b, "[%lld]s", (long long)n);
    else sprintf(b, "[%lld/%lld]s", (long long)n, (long long)d);
    return b;
}

bool dur_text(struct str *o, val v) {
    char b[60];
    if (!IS(v, R_DUR)) return false;
    count_text(o, count_of(v.na), true);
    str_fmt(o, "%s", unit(v.na->ty, b));
    return true;
}

static void civil(i64 days, i64 *y, int *m, int *d)  // the date of a day since 1970

{
    i64 z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100),
        mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1), *m = (int)(mp < 10 ? mp + 3 : mp - 9), *y = yoe + era * 400 + (*m <= 2);
}

static void chrono_text(struct str *o, val v, const char *f, int n)  // the part of a format behind the colon, with %

{
    static const char *const days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *const months[] = { "January", "February", "March", "April", "May", "June", "July", "August",
        "September", "October", "November", "December" };
    bool time = IS(v, R_TIME);
    struct nat *d = time ? v.na->a.na : v.na;
    i64 pn, pd, ns = dur_ns(vobj(T_NAT, d)), y = 1970;
    int m = 1, day = 1, frac = 0;
    period(d->ty, &pn, &pd);
    for (i64 k = 1; frac < 9 && pd > 1 && k % pd; k *= 10) frac++;  // digits behind the seconds
    if (flt_rep(d->ty)) frac = 6;
    bool neg = !time && ns < 0;
    if (neg) ns = -ns;
    i64 whole = ns / 86400000000000ll - (ns % 86400000000000ll < 0), in = ns - whole * 86400000000000ll;
    i64 h = time ? in / 3600000000000ll : ns / 3600000000000ll, mi = in / 60000000000ll % 60, s = in / 1000000000 % 60,
        sub = in % 1000000000;
    if (time) civil(whole, &y, &m, &day);
    int wd = (int)(((whole + 4) % 7 + 7) % 7);
    static const int before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    bool leap = (y % 4 == 0 && y % 100) || y % 400 == 0;
    for (int i = 0; i < n; i++) {
        if (f[i] != '%' || i + 1 >= n) {
            str_add(o, f + i, 1);
            continue;
        }
        if (f[++i] == 'E' || f[i] == 'O') i++;
        if (neg && strchr("HIMSTRQ", f[i])) str_add(o, "-", 1), neg = false;
        switch (f[i]) {
        case 'Y': str_fmt(o, "%04lld", (long long)y); break;
        case 'C': str_fmt(o, "%02lld", (long long)y / 100); break;
        case 'y': str_fmt(o, "%02d", (int)(y % 100)); break;
        case 'm': str_fmt(o, "%02d", m); break;
        case 'd': str_fmt(o, "%02d", day); break;
        case 'e': str_fmt(o, "%2d", day); break;
        case 'F': str_fmt(o, "%04lld-%02d-%02d", (long long)y, m, day); break;
        case 'D': str_fmt(o, "%02d/%02d/%02d", m, day, (int)(y % 100)); break;
        case 'b':
        case 'h': str_fmt(o, "%.3s", months[m - 1]); break;
        case 'B': str_fmt(o, "%s", months[m - 1]); break;
        case 'a': str_fmt(o, "%.3s", days[wd]); break;
        case 'A': str_fmt(o, "%s", days[wd]); break;
        case 'u': str_fmt(o, "%d", wd ? wd : 7); break;
        case 'w': str_fmt(o, "%d", wd); break;
        case 'j':
            if (time) str_fmt(o, "%03d", before[m - 1] + day + (leap && m > 2));
            else str_fmt(o, "%lld", (long long)(ns / 86400000000000ll));
            break;
        case 'H': str_fmt(o, "%02lld", (long long)h); break;
        case 'I': str_fmt(o, "%02lld", (long long)(h % 12 ? h % 12 : 12)); break;
        case 'M': str_fmt(o, "%02lld", (long long)mi); break;
        case 'R': str_fmt(o, "%02lld:%02lld", (long long)h, (long long)mi); break;
        case 'T':
        case 'X':
            str_fmt(o, "%02lld:%02lld:", (long long)h, (long long)mi);
            // fall through
        case 'S':
            str_fmt(o, "%02lld", (long long)s);
            if (frac) {
                char b[12];
                sprintf(b, "%09lld", (long long)sub);
                str_fmt(o, ".%.*s", frac, b);
            }
            break;
        case 'r':
            str_fmt(o, "%02lld:%02lld:%02lld %s", (long long)(h % 12 ? h % 12 : 12), (long long)mi, (long long)s,
                h % 24 < 12 ? "AM" : "PM");
            break;
        case 'p': str_fmt(o, "%s", h % 24 < 12 ? "AM" : "PM"); break;
        case 'c':
            str_fmt(o, "%.3s %.3s %2d %02lld:%02lld:%02lld %lld", days[wd], months[m - 1], day, (long long)h,
                (long long)mi, (long long)s, (long long)y);
            break;
        case 'x': str_fmt(o, "%02d/%02d/%02d", m, day, (int)(y % 100)); break;
        case 'Z': str_fmt(o, "UTC"); break;
        case 'z': str_fmt(o, "+0000"); break;
        case 'Q': count_text(o, count_of(d), false); break;
        case 'q': {
            char b[60];
            str_fmt(o, "%s", unit(d->ty, b));
            break;
        }
        case 'n': str_add(o, "\n", 1); break;
        case 't': str_add(o, "\t", 1); break;
        case '%': str_add(o, "%", 1); break;
        default: throw_new("format_error", "format error: invalid conversion specification in chrono-specs");
        }
    }
}

static void time_text(struct str *o, val v)  // a point of time by itself

{
    i64 n, d;
    period(v.na->a.na->ty, &n, &d);
    bool day = d == 1 && n % 86400 == 0;
    chrono_text(o, v, day ? "%F" : "%F %T", day ? 2 : 5);
}

static bool dur_oper(int op, val x, val y, val *r) {
    if (IS(x, R_DUR) && (y.t == T_NIL || op == E_INCPRE || op == E_DECPRE || op == E_INCPOST || op == E_DECPOST)) {
        struct nat *d = x.na;
        switch (op) {
        case E_NEG: *r = dur_new(d->ty, unary(E_NEG, count_of(d))); return true;
        case E_POS: *r = x; return true;
        case E_INCPRE:
        case E_DECPRE: d->i += op == E_INCPRE ? 1 : -1, d->x += op == E_INCPRE ? 1 : -1, *r = ref_obj(x); return true;
        case E_INCPOST:
        case E_DECPOST:
            *r = dur_new(d->ty, count_of(d)), d->i += op == E_INCPOST ? 1 : -1, d->x += op == E_INCPOST ? 1 : -1;
            return true;
        }
        return false;
    }
    if (IS(x, R_TIME) || IS(y, R_TIME)) {
        bool set = op >= 256;
        int p = set ? op >> 8 : op;
        struct type *clock = targ_of(IS(x, R_TIME) ? x.na->ty : y.na->ty, 0);
        val a = IS(x, R_TIME) ? x.na->a : x, b = IS(y, R_TIME) ? y.na->a : y, q;
        if (!IS(a, R_DUR) || !IS(b, R_DUR) || !dur_oper(p, a, b, &q)) return false;
        if (p >= E_LT && p <= E_CMP3) return *r = q, true;
        if (p != E_ADD && p != E_SUB) return false;
        if (p == E_SUB && IS(x, R_TIME) && IS(y, R_TIME)) return *r = q, true;
        if (set) x.na->a = dur_cast(q.na, x.na->a.na->ty), *r = ref_obj(x);
        else *r = time_new(clock, q);
        return true;
    }
    if (IS(x, R_DUR) && IS(y, R_DUR)) {
        bool set = op >= 256;
        int p = set ? op >> 8 : op;
        struct type *t = common_duration(x.na->ty, y.na->ty);
        val a = count_of(dur_cast(x.na, t).na), b = count_of(dur_cast(y.na, t).na);
        if (p >= E_LT && p <= E_CMP3) return *r = compare(p, a, b), true;
        if (p == E_DIV) return *r = arith(E_DIV, a, b), true;
        if (p != E_ADD && p != E_SUB && p != E_MOD) return false;
        val q = dur_new(t, arith(p, a, b));
        if (set) {
            q = dur_cast(q.na, x.na->ty);
            x.na->i = q.na->i, x.na->x = q.na->x, *r = ref_obj(x);
        } else *r = q;
        return true;
    }
    bool set = op >= 256;
    int p = set ? op >> 8 : op;
    if (IS(x, R_DUR) && IS_NUM(y) && (p == E_MUL || p == E_DIV || p == E_MOD)) {
        val c = arith(p, count_of(x.na), y);
        i64 n, d;
        period(x.na->ty, &n, &d);
        val q = dur_new(set ? x.na->ty : dur_type(prim(c.t), n, d), c);
        if (set) x.na->i = q.na->i, x.na->x = q.na->x, *r = ref_obj(x);
        else *r = q;
        return true;
    }
    if (IS(y, R_DUR) && IS_NUM(x) && op == E_MUL) return dur_oper(op, y, x, r);
    return false;
}

static val dur_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (!t->narg) t = n && w.t == T_NAT ? w.na->ty : dur_type(prim(T_I64), 1, 1);
    if (t->narg == 1) t = dur_type(t->arg[0], 1, 1);
    if (!n) return dur_new(t, vint(0));
    if (IS(w, R_DUR)) return dur_cast(w.na, t);
    if (!IS_NUM(w)) return NOVAL;
    return dur_new(t, w);
}

static val chrono_call(int id, struct type *t, val *a, int n, bool *ok) {
    val x = n ? follow(a[0]) : NILV;
    if (id == N_abs && IS(x, R_DUR))
        return (flt_rep(x.na->ty) ? x.na->x < 0 : x.na->i < 0) ? dur_new(x.na->ty, unary(E_NEG, count_of(x.na))) : x;
    if (!t || (!IS(x, R_DUR) && !IS(x, R_TIME))) return *ok = false, NILV;
    if (IS(x, R_TIME)) {
        val d = chrono_call(id == N_time_point_cast ? N_duration_cast : id, t, &x.na->a, 1, ok);
        return time_new(targ_of(x.na->ty, 0), d);
    }
    val r = dur_cast(x.na, t), c;
    if (id == N_floor || id == N_ceil) {
        dur_oper(id == N_floor ? E_GT : E_LT, r, x, &c);
        if (c.i) dur_oper(id == N_floor ? E_SUB : E_ADD, r, dur_new(t, vint(1)), &r);
        return dur_cast(r.na, t);
    }
    if (id == N_round) {  // to the nearest one, halves to the even one
        r = chrono_call(N_floor, t, a, n, ok);
        val up = dur_new(t, arith(E_ADD, count_of(r.na), vint(1))), d0, d1;
        dur_oper(E_SUB, x, r, &d0), dur_oper(E_SUB, up, x, &d1);
        val lt, gt;
        dur_oper(E_LT, d0, d1, &lt), dur_oper(E_GT, d0, d1, &gt);
        return lt.i ? r : gt.i ? up : r.na->i & 1 ? up : r;
    }
    return r;
}

// ---- <ctime> ------------------------------------------------------------------------------------
static struct tm tm_get(val v) {
    struct tm t = { 0 };
    v = follow(v);
    if (v.t == T_PTR && v.o) v = load(v);
    if (v.t != T_OBJ || v.in->c->nf < 9) bad_type("a std::tm is needed here");
    int *p[] = { &t.tm_sec, &t.tm_min, &t.tm_hour, &t.tm_mday, &t.tm_mon, &t.tm_year, &t.tm_wday, &t.tm_yday,
        &t.tm_isdst };
    for (int i = 0; i < 9; i++) *p[i] = (int)v.in->f[i].i;
    return t;
}

static void tm_put(val v, const struct tm *t) {
    v = follow(v);
    if (v.t == T_PTR && v.o) v = load(v);
    int l[] = { t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday,
        t->tm_isdst };
    for (int i = 0; i < 9 && v.t == T_OBJ; i++) v.in->f[i] = vint(l[i]);
}

void tm_text(struct str *o, val v, const char *f) {
    char b[500];
    struct tm t = tm_get(v);
    if (*f && strftime(b, sizeof b, f, &t)) str_add(o, b, (int)strlen(b));
}

static bool tm_num(struct nat *st, int most, int *to) {
    int n = 0, k = 0;
    while (k < most && isdigit(stream_peek(st))) n = n * 10 + stream_getc(st) - '0', k++;
    *to = n;
    return k > 0;
}

bool tm_read(struct nat *st, val v, const char *f)  // std::get_time

{
    static const char names[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    struct tm t = tm_get(v);
    int n;
    bool ok = true;
    for (; *f && ok; f++) {
        if (isspace((u8)*f)) {
            while (isspace(stream_peek(st))) stream_getc(st);
            continue;
        }
        if (*f != '%') {
            ok = stream_peek(st) == (u8)*f;
            if (ok) stream_getc(st);
            continue;
        }
        switch (*++f) {
        case 'Y': ok = tm_num(st, 4, &n), t.tm_year = n - 1900; break;
        case 'y': ok = tm_num(st, 2, &n), t.tm_year = n < 69 ? n + 100 : n; break;
        case 'm': ok = tm_num(st, 2, &n) && n >= 1 && n <= 12, t.tm_mon = n - 1; break;
        case 'd':
        case 'e': ok = tm_num(st, 2, &n) && n >= 1 && n <= 31, t.tm_mday = n; break;
        case 'H':
        case 'I': ok = tm_num(st, 2, &n) && n < 24, t.tm_hour = n; break;
        case 'M': ok = tm_num(st, 2, &n) && n < 60, t.tm_min = n; break;
        case 'S': ok = tm_num(st, 2, &n) && n < 61, t.tm_sec = n; break;
        case 'j': ok = tm_num(st, 3, &n), t.tm_yday = n - 1; break;
        case 'F':
            tm_put(v, &t);
            ok = tm_read(st, v, "%Y-%m-%d"), t = tm_get(v);
            break;
        case 'T':
            tm_put(v, &t);
            ok = tm_read(st, v, "%H:%M:%S"), t = tm_get(v);
            break;
        case 'R':
            tm_put(v, &t);
            ok = tm_read(st, v, "%H:%M"), t = tm_get(v);
            break;
        case 'D':
            tm_put(v, &t);
            ok = tm_read(st, v, "%m/%d/%y"), t = tm_get(v);
            break;
        case 'b':
        case 'B':
        case 'h': {
            char b[4] = { 0 };
            for (int i = 0; i < 3 && isalpha(stream_peek(st)); i++) b[i] = (char)tolower(stream_getc(st));
            const char *p = b[2] ? strstr(names, b) : NULL;
            ok = p && (p - names) % 3 == 0;
            if (ok) t.tm_mon = (int)(p - names) / 3;
            while (ok && *f != 'h' && isalpha(stream_peek(st))) stream_getc(st);
            break;
        }
        default: ok = false;
        }
    }
    tm_put(v, &t);
    return ok;
}

val c_tm(int id, val *a, int n) {
    val x = n ? follow(a[0]) : NILV;
    struct tm t;
    time_t s;
    char b[200];
    switch (id) {
    case N_time:
        s = time(NULL);
        if (x.t == T_PTR && x.o) x.t = T_REF, store(x, vlong(s));
        return vlong(s);
    case N_clock: return vlong(clock());
    case N_difftime: return vdbl((double)to_i(x) - (double)to_i(a[1]));
    case N_localtime:
    case N_gmtime: {
        s = to_i(load(x));
        if (id == N_localtime) localtime_r(&s, &t);
        else gmtime_r(&s, &t);
        val o = lib_class("tm", NULL, 0);
        tm_put(o, &t);
        return ptr_to(o, o.in->c);
    }
    case N_mktime: t = tm_get(x), s = mktime(&t), tm_put(x, &t); return vlong(s);
    case N_strftime: {
        t = tm_get(a[3]);
        size_t k = strftime(b, sizeof b, to_str(follow(a[2]))->s, &t);
        if ((i64)k >= to_i(a[1])) return vsize(0);
        put_back_text(x, b, k, true);
        return vsize(k);
    }
    case N_ctime: s = to_i(load(x)), ctime_r(&s, b); return cstr(str_new(b, (int)strlen(b)), 0);
    case N_asctime: t = tm_get(x), asctime_r(&t, b); return cstr(str_new(b, (int)strlen(b)), 0);
    }
    return NOVAL;
}

// ---- std::format --------------------------------------------------------------------------------
struct fspec {
    char fill[5];
    char align, sign, type;
    bool alt, zero, colon;
    int width, prec;
    const char *rest;
    int nrest;
};

struct fargs {
    val *a;
    int n, next;
};

static _Noreturn void bad_format(const char *s) { throw_new("format_error", "format error: %s", s); }
static val next_arg(struct fargs *g, const char **f, const char *e)  // an argument by number or the next one

{
    int i;
    if (*f < e && isdigit((u8) * *f)) {
        if (g->next > 0) bad_format("conflicting indexing style in format string");
        for (i = 0; *f < e && isdigit((u8) * *f); ++*f) i = i * 10 + **f - '0';
        g->next = -1;
    } else {
        if (g->next < 0) bad_format("conflicting indexing style in format string");
        i = g->next++;
    }
    if (i >= g->n) bad_format("invalid arg-id in format string");
    return g->a[i];
}

static int nested_num(struct fargs *g, const char **f, const char *e)  // 12 or {} or {1}

{
    int n = 0;
    if (*f < e && **f == '{') {
        ++*f;
        val v = follow(next_arg(g, f, e));
        if (*f >= e || **f != '}') bad_format("invalid width or precision in format-spec");
        ++*f;
        if (!IS_INT(v) || to_i(v) < 0)
            bad_format("argument used for width or precision must be a non-negative integer");
        return (int)to_i(v);
    }
    for (; *f < e && isdigit((u8) * *f); ++*f) n = n * 10 + **f - '0';
    return n;
}

// ends in front of "}" or ":"
static const char *read_fspec(struct fargs *g, struct fspec *s, const char *f, const char *e) {
    *s = (struct fspec){ .fill = " ", .width = 0, .prec = -1 };
    if (f < e && *f != '{' && *f != '}') {
        const char *p = f;
        utf8_get(&p, e);
        if (p < e && strchr("<>^", *p))
            memcpy(s->fill, f, (size_t)MIN(p - f, 4)), s->fill[MIN(p - f, 4)] = 0, s->align = *p, f = p + 1;
        else if (strchr("<>^", *f)) s->align = *f++;
    }
    if (f < e && strchr("+- ", *f)) s->sign = *f++;
    if (f < e && *f == '#') s->alt = true, f++;
    if (f < e && *f == '0') s->zero = true, f++;
    if (f < e && (isdigit((u8)*f) || *f == '{')) s->width = nested_num(g, &f, e);
    if (f < e && *f == '.') {
        f++;
        if (f >= e || !(isdigit((u8)*f) || *f == '{')) bad_format("missing precision after '.' in format string");
        s->prec = nested_num(g, &f, e);
    }
    if (f < e && *f == 'L') f++;
    s->rest = f;
    if (f < e && *f != '}' && *f != ':') s->type = *f++;
    return f;
}

static int width_of(const char *s, int n) {
    int w = 0;
    for (const char *e = s + n; s < e;) {
        u32 c = utf8_get(&s, e);
        w += (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) ||
                (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) ||
                (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) ||
                (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD)
            ? 2
            : 1;
    }
    return w;
}

static void pad(struct str *o, const struct fspec *s, const char *t, int n, char usual) {
    int w = s->width ? width_of(t, n) : 0, k = s->width - w;
    char al = s->align ? s->align : usual;
    int left = k <= 0 ? 0 : al == '>' ? k : al == '^' ? k / 2 : 0;
    for (int i = 0; i < left; i++) str_add(o, s->fill, (int)strlen(s->fill));
    str_add(o, t, n);
    for (int i = left; i < k; i++) str_add(o, s->fill, (int)strlen(s->fill));
}

// lead: sign and prefix; zeros come behind them
static void pad_num(struct str *o, const struct fspec *s, const char *t, int n, int lead) {
    if (s->zero && !s->align && s->width > n) {
        str_add(o, t, lead);
        for (int i = n; i < s->width; i++) str_add(o, "0", 1);
        str_add(o, t + lead, n - lead);
        return;
    }
    pad(o, s, t, n, '>');
}

static void f_debug(struct str *o, const char *t, int n, char q)  // "a\n"

{
    str_add(o, &q, 1);
    for (const char *s = t, *e = t + n; s < e;) {
        const char *p = s;
        u8 b = (u8)*s;
        u32 c = utf8_get(&s, e);
        if (c == '\t') str_add(o, "\\t", 2);
        else if (c == '\n') str_add(o, "\\n", 2);
        else if (c == '\r') str_add(o, "\\r", 2);
        else if (c == '\\' || c == (u32)q) str_add(o, "\\", 1), str_add(o, p, 1);
        else if (c < 32 || c == 127) str_fmt(o, "\\u{%x}", c);
        else if (c == 0xFFFD && b != 0xEF) str_fmt(o, "\\x{%x}", b);
        else str_add(o, p, (int)(s - p));
    }
    str_add(o, &q, 1);
}

static void f_int(struct str *o, const struct fspec *s, u64 u, bool neg) {
    char b[80], d[70];
    int n = 0, k = 0,
        base = s->type == 'x' || s->type == 'X' ? 16
        : s->type == 'b' || s->type == 'B'      ? 2
        : s->type == 'o'                        ? 8
                                                : 10;
    if (neg) b[n++] = '-';
    else if (s->sign == '+' || s->sign == ' ') b[n++] = s->sign;
    if (s->alt && base != 10 && !(base == 8 && !u)) {
        b[n++] = '0';
        if (base != 8) b[n++] = s->type;
    }
    int lead = n;
    do d[k++] = "0123456789abcdef"[u % (u64)base];
    while (u /= (u64)base);
    while (k--) b[n++] = s->type == 'X' ? (char)toupper(d[k]) : d[k];
    pad_num(o, s, b, n, lead);
}

static void shortest_text(struct str *o, double x, bool f32, bool upper)  // what to_chars(x) gives

{
    char d[40];
    int e10, n;
    if (x < 0 || signbit(x)) str_add(o, "-", 1), x = -x;
    if (x == 0) {
        str_add(o, "0", 1);
        return;
    }
    n = shortest(x, f32, d, &e10);
    while (n > 1 && d[n - 1] == '0') n--;
    int last = e10 - n + 1, lo = -(n + 3) + (n == 1), hi = 5 - (n == 1);  // the exponent of the last digit
    if (last >= lo && last <= hi) {
        if (last > 0 && n + last > 16) str_fmt(o, "%.0f", x);
        else if (last >= 0) {
            str_add(o, d, n);
            for (int i = 0; i < last; i++) str_add(o, "0", 1);
        } else if (e10 >= 0) str_add(o, d, e10 + 1), str_add(o, ".", 1), str_add(o, d + e10 + 1, n - e10 - 1);
        else {
            str_add(o, "0.", 2);
            for (int i = 0; i < -e10 - 1; i++) str_add(o, "0", 1);
            str_add(o, d, n);
        }
        return;
    }
    str_add(o, d, 1);
    if (n > 1) str_add(o, ".", 1), str_add(o, d + 1, n - 1);
    str_fmt(o, "%c%c%02d", upper ? 'E' : 'e', e10 < 0 ? '-' : '+', abs(e10));
}

static void f_float(struct str *o, const struct fspec *s, double x, bool f32) {
    struct str *b = str_room(40);
    char type = s->type;
    bool upper = type && isupper((u8)type);
    int lead = 0;
    if (signbit(x)) str_add(b, "-", 1), x = -x, lead = 1;
    else if (s->sign == '+' || s->sign == ' ') str_add(b, &s->sign, 1), lead = 1;
    if (isnan(x) || isinf(x)) {
        str_add(b, isnan(x) ? upper ? "NAN" : "nan" : upper ? "INF" : "inf", 3);
        pad(o, s, b->s, (int)b->len, '>');
        return;
    }
    switch (type) {
    case 0:
        if (s->prec < 0) shortest_text(b, x, f32, false);
        else double_text(b, x, s->prec, 0, false, s->alt);
        break;
    case 'f':
    case 'F': str_fmt(b, s->alt ? "%#.*f" : "%.*f", s->prec < 0 ? 6 : s->prec, x); break;
    case 'e':
    case 'E': str_fmt(b, upper ? "%.*E" : "%.*e", s->prec < 0 ? 6 : s->prec, x); break;
    case 'g':
    case 'G':
        str_fmt(b, s->alt ? upper ? "%#.*G" : "%#.*g" : upper ? "%.*G" : "%.*g", s->prec < 0 ? 6 : s->prec, x);
        break;
    case 'a':
    case 'A': {
        char h[60];
        if (s->prec < 0) snprintf(h, sizeof h, "%a", x);
        else snprintf(h, sizeof h, "%.*a", s->prec, x);
        for (char *p = h; upper && *p; p++) *p = (char)toupper(*p);
        str_add(b, h + 2, (int)strlen(h) - 2);
        break;
    }
    default: bad_format("invalid type specifier for a floating-point argument");
    }
    pad_num(o, s, b->s, (int)b->len, lead);
}

static void f_value(struct str *o, val v, const char *spec, int n, struct fargs *g);

// inside of a range: texts get quotes
static void f_elem(struct str *o, val v, const char *spec, int n, struct fargs *g) {
    val w = follow(v);
    if (!n && (is_text(w) || w.t == T_CHAR)) f_value(o, v, "?", 1, g);
    else f_value(o, v, spec, n, g);
}

static void f_pair(struct str *o, val v, const char *mid, struct fargs *g) {
    if (v.t == T_ENT) {
        f_elem(o, v.e->k, "", 0, g);
        str_fmt(o, "%s", mid);
        f_elem(o, v.e->v, "", 0, g);
        return;
    }
    for (u32 i = 0; i < v.a->n; i++) {
        if (i) str_fmt(o, "%s", mid);
        f_elem(o, aget(v.a, i), "", 0, g);
    }
}

static void f_range(struct str *o, val w, const char *spec, int n, struct fargs *g) {
    struct fspec s;
    const char *e = spec + n, *f = spec;
    struct str *b = str_room(60);
    bool map = w.t == T_MAP && w.m->kind != M_LIST && !w.m->set, set = w.t == T_MAP && w.m->kind != M_LIST && w.m->set,
         plain = false, first = true;
    f = read_fspec(g, &s, f, e);
    if (s.type == '?' && f < e && *f == 's') f++, s.type = 'S';
    else if (s.type == 'n' && f < e && *f == 'm') f++, plain = true;
    if (s.type == 'n') plain = true;
    if (s.type == 's' || s.type == 'S') {
        struct str *t = str_room(40);
        struct rng r;
        rng_all(&r, w);
        for (i64 i = 0; i < r.n; i++) {
            char c = (char)to_i(rng_get(&r, i));
            str_add(t, &c, 1);
        }
        if (s.type == 'S') f_debug(b, t->s, (int)t->len, '"');
        else str_add(b, t->s, (int)t->len);
        pad(o, &s, b->s, (int)b->len, '<');
        return;
    }
    const char *rest = f < e && *f == ':' ? f + 1 : "";
    int nrest = f < e && *f == ':' ? (int)(e - f - 1) : 0;
    bool pairs = map || s.type == 'm';
    if (!plain) str_add(b, pairs || set ? "{" : "[", 1);
    if (w.t == T_MAP)
        for (struct ent *q = w.m->head; q; q = q->next, first = false) {
            if (!first) str_add(b, ", ", 2);
            if (map) f_pair(b, vobj(T_ENT, q), ": ", g);
            else f_elem(b, q->k, rest, nrest, g);
        }
    else {
        struct rng r;
        rng_all(&r, w);
        for (i64 i = 0; i < r.n; i++, first = false) {
            if (!first) str_add(b, ", ", 2);
            val x = rng_get(&r, i), y = follow(x);
            if (pairs && (y.t == T_ENT || (y.t == T_ARR && y.a->n == 2))) f_pair(b, y, ": ", g);
            else f_elem(b, x, rest, nrest, g);
        }
    }
    if (!plain) str_add(b, pairs || set ? "}" : "]", 1);
    pad(o, &s, b->s, (int)b->len, '<');
}

static val ctx_new(val out, struct str *text, i64 from, i64 to) {
    val c = nat_val(R_CTX, TY0("format_context"), out);
    c.na->b = vS(text), c.na->i = from, c.na->j = to;
    return c;
}

static void f_user(struct str *o, val v, const char *spec, int n)  // std::formatter<T> of the program

{
    val w = follow(v);
    struct dcl *d = find_in(cpp_std, intern("formatter", 9));
    struct type *t = hashed(cpp_type_of(w)), *u = d && d->c ? mk_name(d->s, d->c, &t, 1) : NULL;
    struct cls *c = u ? cls_for(u, NULL) : NULL;
    if (!c || c == d->c || !CC(c)->general) {
        if (w.t == T_OBJ && w.in->c->kind != C_ENUM) {
            bool ok;
            val s = cpp_conv_op(w, TY0("string"), &ok);
            if (ok) return f_value(o, s, spec, n, NULL);
        }
        bad_type("std::format: there is no std::formatter<%s>", type_str(t));
    }
    struct str *text = str_room(n + 2);
    str_add(text, spec, n), str_add(text, "}", 1);
    val f = cpp_make(u, NULL, NULL, 0, false), ctx = ctx_new(NILV, text, 0, (i64)text->len), out = vS(o);
    out = iter_new_insert(0, out, NILV);
    val r = user_call(ref_obj(f), intern("parse", 5), &ctx, 1);
    if (r.t == T_TAGS) bad_type("std::formatter<%s> has no function parse", type_str(t));
    val a[2] = { v.t == T_REF ? rset(v, rflags(v) | KONST) : v, ref_obj(ctx_new(out, text, 0, 0)) };
    r = user_call(ref_obj(f), intern("format", 6), a, 2);
    if (r.t == T_TAGS) bad_type("std::formatter<%s> has no function format", type_str(t));
}

static void f_value(struct str *o, val v, const char *spec, int n, struct fargs *g) {
    struct fspec s;
    struct fargs no = { 0 };
    val w = follow(v);
    if (!g) g = &no;
    if (w.t == T_I32 && w.x) {  // enumerations need a formatter
        f_user(o, v, spec, n);
        return;
    }
    if (IS(w, R_REFW) || IS(w, R_ATOMIC)) {
        f_value(o, w.na->a, spec, n, g);
        return;
    }
    if (IS(w, R_DUR) || IS(w, R_TIME)) {
        const char *p = memchr(spec, '%', (size_t)n);
        read_fspec(g, &s, spec, spec + (p ? p - spec : n));
        struct str *b = str_room(40);
        if (p) chrono_text(b, w, p, (int)(spec + n - p));
        else if (IS(w, R_TIME)) time_text(b, w);
        else if (flt_rep(w.na->ty)) {
            char u[60];
            shortest_text(b, w.na->x, false, false);
            str_fmt(b, "%s", unit(w.na->ty, u));
        } else dur_text(b, w);
        pad(o, &s, b->s, (int)b->len, '<');
        return;
    }
    if (w.t == T_OBJ || w.t == T_NAT || w.t == T_FUN) {
        if (IS(w, R_NONE) && w.na->i == N_id) {
            struct str *b = str_room(20);
            std_text(b, w), read_fspec(g, &s, spec, spec + n), pad(o, &s, b->s, (int)b->len, '>');
            return;
        }
        if (IS(w, R_PATH)) w = w.na->a;
        else if (IS(w, R_SLICE)) {
            f_range(o, w, spec, n, g);
            return;
        } else {
            f_user(o, v, spec, n);
            return;
        }
    }
    if (is_text(w) ||
        (w.t == T_ARR && w.a->h.flag == A_ARRAY && w.a->h.ek == T_CHAR && w.a->ty && w.a->ty->k == TY_ARR)) {
        struct str *t = to_str(w);
        const char *p = read_fspec(g, &s, spec, spec + n);
        if (p < spec + n || (s.type && s.type != 's' && s.type != '?'))
            bad_format("invalid type specifier for a string argument");
        int len = (int)t->len;
        if (s.prec >= 0) {
            const char *q = t->s, *e = t->s + len;
            for (int k = 0; q < e;) {
                const char *was = q;
                u32 c = utf8_get(&q, e);
                (void)c;
                if ((k += width_of(was, (int)(q - was))) > s.prec) {
                    q = was;
                    break;
                }
            }
            len = (int)(q - t->s);
        }
        if (s.type == '?') {
            struct str *b = str_room(len + 8);
            f_debug(b, t->s, len, '"');
            pad(o, &s, b->s, (int)b->len, '<');
        } else pad(o, &s, t->s, len, '<');
        return;
    }
    if (w.t == T_ENT || (w.t == T_ARR && w.a->h.flag == A_TUPLE)) {
        read_fspec(g, &s, spec, spec + n);
        struct str *b = str_room(40);
        if (s.type != 'n' && s.type != 'm') str_add(b, "(", 1);
        f_pair(b, w, s.type == 'm' ? ": " : ", ", g);
        if (s.type != 'n' && s.type != 'm') str_add(b, ")", 1);
        pad(o, &s, b->s, (int)b->len, '<');
        return;
    }
    if (w.t == T_ARR || w.t == T_MAP || w.t == T_IT) {
        f_range(o, w, spec, n, g);
        return;
    }
    const char *p = read_fspec(g, &s, spec, spec + n);
    if (p < spec + n) bad_format("invalid format-spec");
    if (w.t == T_PTR || w.t == T_NIL) {
        char b[40];
        int k = snprintf(b, sizeof b, "0x%llx", (unsigned long long)(w.t == T_NIL ? 0 : w.u));
        pad_num(o, &s, b, k, 2);
        return;
    }
    if (w.t == T_BOOL && (!s.type || s.type == 's')) {
        pad(o, &s, w.i ? "true" : "false", w.i ? 4 : 5, '<');
        return;
    }
    if ((w.t == T_CHAR && !s.type) || s.type == 'c' || (s.type == '?' && w.t == T_CHAR)) {
        if (IS_FLT(w)) bad_format("invalid type specifier for a floating-point argument");
        char c = (char)to_i(w);
        if (s.type == '?') {
            struct str *b = str_room(8);
            f_debug(b, &c, 1, '\'');
            pad(o, &s, b->s, (int)b->len, '<');
        } else pad(o, &s, &c, 1, '<');
        return;
    }
    if (IS_FLT(w)) {
        f_float(o, &s, w.d, w.t == T_F32);
        return;
    }
    if (s.type && !strchr("dxXbBo", s.type)) bad_format("invalid type specifier for an integer argument");
    if (s.prec >= 0) bad_format("precision is not allowed for an integer argument");
    bool neg = w.t <= T_I64 && w.i < 0;
    f_int(o, &s, neg ? 0 - (u64)w.i : w.u, neg);
}

val format_text(struct str *o, const char *f, int len, val *a, int n) {
    struct fargs g = { a, n, 0 };
    const char *e = f + len;
    while (f < e) {
        const char *p = f;
        while (p < e && *p != '{' && *p != '}') p++;
        str_add(o, f, (int)(p - f));
        if ((f = p) >= e) break;
        if (f + 1 < e && f[1] == *f) {
            str_add(o, f, 1), f += 2;
            continue;
        }
        if (*f == '}') bad_format("unmatched '}' in format string");
        if (++f >= e) bad_format("unmatched '{' in format string");
        val v = next_arg(&g, &f, e);
        const char *spec = f;
        if (f < e && *f == ':') {
            int d = 1;
            for (spec = ++f; f < e; f++)
                if (*f == '{') d++;
                else if (*f == '}' && !--d) break;
        }
        if (f >= e || *f != '}') bad_format("unmatched '{' in format string");
        f_value(o, v, spec, (int)(f - spec), &g);
        f++;
    }
    return vS(o);
}

static val write_out(val to, struct str *s)  // the characters go to an iterator

{
    to = follow(to);
    if (IS(to, R_INSERT) && follow(to.na->a).t == T_STR && !to.na->i) {
        struct str *t = follow(to.na->a).s;
        str_add(t, s->s, (int)s->len);
        t->hash = 0, t->ascii = 2;
        return to;
    }
    if (IS(to, R_SITER) && (to.na->i & 1)) {
        stream_text(to.na->a.na, s->s, (int)s->len);
        return to;
    }
    if (to.t == T_ARR) to = (val){ .t = T_PTR, .k = AT_ELEM, .o = to.o };
    for (u32 i = 0; i < s->len; i++) {
        val c = mk(T_CHAR, s->s[i]);
        if (to.t == T_NAT && (to.na->type == R_INSERT || to.na->type == R_SITER)) insert_out(to.na, c);
        else cpp_assign(it_get(to), c), to = it_inc(to, 1);
    }
    return to;
}

static val format_call(int id, val *a, int n, bool *ok) {
    struct str *o = str_room(80), *f;
    int at = id == N_format_to || id == N_vformat_to ? 1 : id == N_format_to_n ? 2 : 0;
    val x = n ? follow(a[0]) : NILV;
    if (id == N_make_format_args) {
        struct arr *l = arr_new(A_TUPLE, 0, (u32)n);
        for (int i = 0; i < n; i++) RAW(l)[i] = a[i];
        l->ty = TY0("format_args");
        return vA(l);
    }
    if (id == N_print || id == N_println) {
        struct nat *st = NULL;
        if (IS(x, R_STREAM)) st = x.na, a++, n--;
        if (n) f = to_str(follow(a[0])), format_text(o, f->s, (int)f->len, a + 1, n - 1);
        if (id == N_println) str_add(o, "\n", 1);
        stream_text(st ? st : stream_std(0).na, o->s, (int)o->len);
        return NILV;
    }
    if (n <= at || !is_text(follow(a[at]))) return *ok = false, NILV;
    f = to_str(follow(a[at]));
    if (id == N_vformat || id == N_vformat_to) {
        val l = follow(a[at + 1]);
        if (l.t != T_ARR) return *ok = false, NILV;
        format_text(o, f->s, (int)f->len, RAW(l.a), (int)l.a->n);
    } else format_text(o, f->s, (int)f->len, a + at + 1, n - at - 1);
    switch (id) {
    case N_formatted_size: return vsize(o->len);
    case N_format_to:
    case N_vformat_to: return write_out(x, o);
    case N_format_to_n: {
        i64 all = o->len, most = to_i(a[1]);
        if (all > most) o->len = (u32)MAX(most, 0);
        val r = pair(write_out(x, o), vlong(all));
        r.a->ty = NULL;
        return r;
    }
    }
    return vS(o);
}

// ---- random numbers -----------------------------------------------------------------------------
struct twister {
    u32 at;
    u64 x[624];
};

#define TW(g) ((struct twister *)((struct buf *)(g)->p)->data)

static void tw_seed(struct nat *g, u64 s) {
    if (!g->p) {
        struct buf *b = gc_new(K_BUF, sizeof *b + sizeof(struct twister));
        b->h.ek = B_DATA, b->n = sizeof(struct twister), g->p = b;
    }
    struct twister *t = TW(g);
    bool big = g->i == N_mt19937_64;
    t->x[0] = big ? s : (u32)s;
    for (int i = 1; i < (big ? 312 : 624); i++)
        t->x[i] = big ? 6364136223846793005ull * (t->x[i - 1] ^ t->x[i - 1] >> 62) + (u64)i
                      : (u32)(1812433253u * ((u32)t->x[i - 1] ^ (u32)t->x[i - 1] >> 30) + (u32)i);
    t->at = big ? 312 : 624;
}

static u64 tw_next(struct nat *g) {
    struct twister *t = TW(g);
    if (g->i == N_mt19937_64) {
        if (t->at >= 312) {
            for (int i = 0; i < 312; i++) {
                u64 y = (t->x[i] & 0xFFFFFFFF80000000ull) | (t->x[(i + 1) % 312] & 0x7FFFFFFFull);
                t->x[i] = t->x[(i + 156) % 312] ^ y >> 1 ^ (y & 1 ? 0xB5026F5AA96619E9ull : 0);
            }
            t->at = 0;
        }
        u64 z = t->x[t->at++];
        z ^= z >> 29 & 0x5555555555555555ull, z ^= z << 17 & 0x71D67FFFEDA60000ull,
            z ^= z << 37 & 0xFFF7EEE000000000ull;
        return z ^ z >> 43;
    }
    if (t->at >= 624) {
        for (int i = 0; i < 624; i++) {
            u32 y = ((u32)t->x[i] & 0x80000000u) | ((u32)t->x[(i + 1) % 624] & 0x7FFFFFFFu);
            t->x[i] = (u32)t->x[(i + 397) % 624] ^ y >> 1 ^ (y & 1 ? 0x9908B0DFu : 0);
        }
        t->at = 0;
    }
    u32 z = (u32)t->x[t->at++];
    z ^= z >> 11, z ^= z << 7 & 0x9D2C5680u, z ^= z << 15 & 0xEFC60000u;
    return z ^ z >> 18;
}

static u64 rng_next(val g) {
    g = follow(g);
    // a generator of the program
    if (!IS(g, R_RNG)) return (u64)to_i(follow(fcall(g.t == T_OBJ ? ref_obj(g) : g, NULL, 0)));
    struct nat *r = g.na;
    switch (r->i) {
    case N_mt19937:
    case N_mt19937_64: return tw_next(r);
    case N_random_device: {
        u32 x = 0;
        if (getrandom(&x, sizeof x, 0) < 0) x = (u32)clock_ns(true);
        return x;
    }
    }
    r->j = (i64)((u64)r->j * (r->i == N_minstd_rand ? 48271u : 16807u) % 2147483647u);
    return (u64)r->j;
}

static void rng_range(val g, u64 *lo, u64 *hi) {
    g = follow(g);
    *lo = 0, *hi = UINT32_MAX;
    if (!IS(g, R_RNG)) {
        val a = g.t == T_OBJ ? user_call(ref_obj(g), intern("min", 3), NULL, 0) : NOVAL,
            b = g.t == T_OBJ ? user_call(ref_obj(g), intern("max", 3), NULL, 0) : NOVAL;
        if (a.t == T_TAGS || b.t == T_TAGS) bad_type("a generator of random numbers needs min() and max()");
        *lo = (u64)to_i(follow(a)), *hi = (u64)to_i(follow(b));
    } else if (g.na->i == N_mt19937_64) *hi = UINT64_MAX;
    else if (g.na->i != N_mt19937 && g.na->i != N_random_device) *lo = 1, *hi = 2147483646;
}

u64 rnd_span(val g) {
    u64 a, b;
    rng_range(g, &a, &b);
    return b - a;
}

u64 rnd_upto(val g, u64 top)  // 0 … top, every number equally often

{
    u64 lo, hi;
    rng_range(g, &lo, &hi);
    u64 range = hi - lo, r;
    if (range > top) {
        u64 n = top + 1;
        if (range == UINT64_MAX) {  // the way of Lemire
            u128 p = (u128)rng_next(g) * n;
            if ((u64)p < n)
                for (u64 t = -n % n; (u64)p < t;) p = (u128)rng_next(g) * n;
            return (u64)(p >> 64);
        }
        if (range == UINT32_MAX) {
            u32 m = (u32)n;
            u64 p = (u64)(u32)rng_next(g) * m;
            if ((u32)p < m)
                for (u32 t = -m % m; (u32)p < t;) p = (u64)(u32)rng_next(g) * m;
            return p >> 32;
        }
        u64 scale = range / n, past = n * scale;
        do r = rng_next(g) - lo;
        while (r >= past);
        return r / scale;
    }
    if (range == top) return rng_next(g) - lo;
    u64 u = range + 1, t;
    do {
        t = u * rnd_upto(g, top / u);
        r = t + (rng_next(g) - lo);
    } while (r > top || r < t);
    return r;
}

static double canonical(val g, bool f32)  // 0 <= x < 1

{
    u64 lo, hi;
    int d = f32 ? 24 : 53;
    rng_range(g, &lo, &hi);
    u64 range = hi - lo;
    if (!((range + 1) & range)) {  // a power of 2
        int bits = __builtin_popcountll(range), k = (d + bits - 1) / bits, all = MIN(k * bits, f32 ? 32 : 64);
        for (;;) {
            u64 sum = rng_next(g) - lo;
            for (int i = k - 1, sh = 0; i > 0; i--) sh += bits, sum |= (rng_next(g) - lo) << sh;
            double r = f32 ? (double)((float)(u32)sum / (float)ldexp(1, all)) : (double)sum / ldexp(1, all);
            if (r < 1) return r;
        }
    }
    u64 n = range + 1, rd = 1ull << d, v = rd, pw = 1;
    int k = 0;
    if (n <= v) do
            v /= n, pw *= n, k++;
        while (v >= n);
    u128 rk = pw;
    if (rd > pw) rk *= n, k++;
    u128 x = rk / rd;
    for (;;) {
        u128 ri = 1, sum = rng_next(g) - lo;
        for (int i = k - 1; i > 0; i--) ri *= n, sum += (u128)(rng_next(g) - lo) * ri;
        double r = f32 ? (double)((float)(u64)(sum / x) / (float)rd) : (double)(u64)(sum / x) / (double)rd;
        if (r < 1) return r;
    }
}

static double normal(struct nat *d, val g, bool f32)  // two at a time; the second one is kept

{
    if (d->j) {
        d->j = 0;
        return d->x;
    }
    double x, y, r2;
    do {
        x = 2 * canonical(g, f32) - 1, y = 2 * canonical(g, f32) - 1;
        if (f32) x = (float)x, y = (float)y, r2 = (float)((float)x * (float)x + (float)y * (float)y);
        else r2 = x * x + y * y;
    } while (r2 > 1 || r2 == 0);
    double m = f32 ? (double)sqrtf(-2 * logf((float)r2) / (float)r2) : sqrt(-2 * log(r2) / r2);
    d->x = f32 ? (double)((float)x * (float)m) : x * m, d->j = 1;
    return f32 ? (double)((float)y * (float)m) : y * m;
}

static i64 poisson(struct nat *d, val g, double mean) {
    if (mean < 12) {
        i64 x = 0;
        double p = 1, end = exp(-mean);
        do p *= canonical(g, false), x++;
        while (p > end);
        return x - 1;
    }
    const double pi4 = 0.7853981633974483096156608458198757, spi2 = 1.2533141373155002512078826424055226;
    double m = floor(mean), lm = log(mean), lfm = lgamma(m + 1), sm = sqrt(m), dx = sqrt(2 * m * log(32 * m / pi4)),
           dd = round(MAX(6.0, MIN(m, dx))), cx = 2 * m + dd, scx = sqrt(cx / 2), cx1 = 1 / cx;
    double c2b = sqrt(pi4 * cx) * exp(cx1), cb = 2 * cx * exp(-dd * cx1 * (1 + dd / 2)) / dd, c1 = sm * spi2,
           c2 = c2b + c1, c3 = c2 + 1, c4 = c3 + 1, c5 = c4 + 1.0129030479320018583185514777512983, c = cb + c5,
           cx2 = 2 * (2 * m + dd), x;
    for (bool again = true; again;) {
        double u = c * canonical(g, false), e = -log(1.0 - canonical(g, false)), w = 0;
        if (u <= c1) {
            double n = normal(d, g, false), y = -fabs(n) * sm - 1;
            x = floor(y), w = -n * n / 2;
            if (x < -m) continue;
        } else if (u <= c2) {
            double n = normal(d, g, false), y = 1 + fabs(n) * scx;
            x = ceil(y), w = y * (2 - y) * cx1;
            if (x > dd) continue;
        } else if (u <= c3) x = -1;
        else if (u <= c4) x = 0;
        else if (u <= c5) x = 1, w = 0.0128205128205128205128205128205128;
        else {
            double v = -log(1.0 - canonical(g, false)), y = dd + v * cx2 / dd;
            x = ceil(y), w = -dd * cx1 * (1 + y / 2);
        }
        again = w - e - x * lm > lfm - lgamma(x + m + 1);
        again |= x + m >= 2147483647.5;
    }
    return (i64)(x + m + 0.49999999999999989);
}

static i64 waiting(val g, i64 t, double q) {
    i64 x = 0;
    double sum = 0;
    do {
        if (t == x) return x;
        sum += -log(1.0 - canonical(g, false)) / (double)(t - x);
        x++;
    } while (sum <= q);
    return x - 1;
}

static i64 binomial(struct nat *d, val g, i64 t, double p) {
    double p12 = p <= 0.5 ? p : 1.0 - p;
    i64 r;
    if ((double)t * p12 < 8) r = waiting(g, t, -log(1 - p12));
    else {
        const double pi4 = 0.7853981633974483096156608458198757, spi2 = 1.2533141373155002512078826424055226;
        double np = floor((double)t * p12), pa = np / (double)t, p1 = 1 - pa,
               d1 = round(MAX(1.0, sqrt(np * p1 * log(32 * np / (81 * pi4 * p1))))),
               d2 = round(MAX(1.0, sqrt(np * p1 * log(32 * (double)t * p1 / (pi4 * pa)))));
        double s1 = sqrt(np * p1) * (1 + d1 / (4 * np)), s2 = sqrt(np * p1) * (1 + d2 / (4 * ((double)t * p1))),
               c = 2 * d1 / np, a1 = exp(c) * s1 * spi2, a12 = a1 + s2 * spi2, s1s = s1 * s1, s2s = s2 * s2;
        double a123 = a12 + (exp(d1 / ((double)t * p1)) * 2 * s1s / d1 * exp(-d1 * d1 / (2 * s1s))),
               s = a123 + 2 * s2s / d2 * exp(-d2 * d2 / (2 * s2s)), lf = lgamma(np + 1) + lgamma((double)t - np + 1),
               lp1p = log(pa / p1), x = 0, v = 0;
        for (bool again = true; again;) {
            double u = s * canonical(g, false);
            if (u <= a1) {
                double n = normal(d, g, false), y = s1 * fabs(n);
                again = y >= d1;
                if (!again) {
                    double e = -log(1.0 - canonical(g, false));
                    x = floor(y), v = -e - n * n / 2 + c;
                }
            } else if (u <= a12) {
                double n = normal(d, g, false), y = s2 * fabs(n);
                again = y >= d2;
                if (!again) {
                    double e = -log(1.0 - canonical(g, false));
                    x = floor(-y), v = -e - n * n / 2;
                }
            } else if (u <= a123) {
                double e1 = -log(1.0 - canonical(g, false)), e2 = -log(1.0 - canonical(g, false)),
                       y = d1 + 2 * s1s * e1 / d1;
                x = floor(y), v = -e2 + d1 * (1 / ((double)t - np) - y / (2 * s1s)), again = false;
            } else {
                double e1 = -log(1.0 - canonical(g, false)), e2 = -log(1.0 - canonical(g, false)),
                       y = d2 + 2 * s2s * e1 / d2;
                x = floor(-y), v = -e2 - d2 * y / (2 * s2s), again = false;
            }
            again = again || x < -np || x > (double)t - np;
            if (!again) again = v > lf - (lgamma(np + x + 1) + lgamma((double)t - (np + x) + 1)) + x * lp1p;
            again |= x + np >= 2147483647.5;
        }
        x += np + 0.49999999999999989;
        i64 z = waiting(g, t - (i64)x, -log(1 - (p12 - pa) / p1));
        r = (i64)x + z;
    }
    return p12 != p ? t - r : r;
}

static val rng_make(int id, struct type *t, val *a, int n) {
    val r = nat_val(R_RNG, hashed(t), NILV), w = n ? follow(a[0]) : NILV;
    if (IS(w, R_RNG)) return cpp_take(a[0]);
    r.na->i = id;
    if (id == N_mt19937 || id == N_mt19937_64) tw_seed(r.na, n ? (u64)to_i(w) : 5489);
    else if (id != N_random_device) {
        u64 s = n ? (u64)to_i(w) % 2147483647u : 1;
        r.na->j = (i64)(s ? s : 1);
    }
    return r;
}

static val dist_make(int id, struct type *t, val *a, int n) {
    bool real = id == N_uniform_real_distribution || id == N_normal_distribution || id == N_exponential_distribution;
    struct type *e = targ_of(t, 0) ? targ_of(t, 0)
                                   : prim(real                                ? T_F64
                                             : id == N_bernoulli_distribution ? T_BOOL
                                                                              : T_I32);
    val r = nat_val(R_DIST, id == N_bernoulli_distribution ? hashed(t) : lib_type(0, t->name->s, &e, 1), NILV),
        w = n ? follow(a[0]) : NILV;
    struct nat *d = r.na;
    d->i = id;
    if (IS(w, R_DIST)) {
        d->a = w.na->a, d->b = w.na->b, d->c = w.na->c;
        return r;
    }
#define ARG(i, dflt) (n > (i) ? follow(a[i]) : (dflt))
    int tag = e->k == TY_PRIM ? e->tag : T_I32;
    switch (id) {
    case N_uniform_int_distribution:
        d->a = cast_num(ARG(0, vint(0)), tag),
        d->b = n > 1 ? cast_num(ARG(1, vint(0)), tag)
                     : std_static(lib_type(0, "numeric_limits", &e, 1), intern("max", 3), NULL, 0, true);
        break;
    case N_uniform_real_distribution:
        d->a = cast_num(ARG(0, vdbl(0)), tag), d->b = cast_num(ARG(1, vdbl(1)), tag);
        break;
    case N_normal_distribution: d->a = cast_num(ARG(0, vdbl(0)), tag), d->b = cast_num(ARG(1, vdbl(1)), tag); break;
    case N_bernoulli_distribution: d->a = cast_num(ARG(0, vdbl(0.5)), T_F64); break;
    case N_exponential_distribution: d->a = cast_num(ARG(0, vdbl(1)), tag); break;
    case N_poisson_distribution: d->a = cast_num(ARG(0, vdbl(1)), T_F64); break;
    case N_geometric_distribution: d->a = cast_num(ARG(0, vdbl(0.5)), T_F64); break;
    case N_binomial_distribution:
        d->a = cast_num(ARG(0, vint(1)), tag), d->b = cast_num(ARG(1, vdbl(0.5)), T_F64);
        break;
    case N_discrete_distribution: {
        struct arr *p = arr_new(A_LIST, T_F64, 0), *c = arr_new(A_LIST, T_F64, 0);
        struct rng g = { 0 };
        if (n == 2 && !IS_NUM(w)) rng_of(&g, a[0], a[1]);
        else if (n == 1 && is_range(w)) rng_all(&g, a[0]);
        double sum = 0, all = 0;
        for (i64 i = 0; i < (g.n ? g.n : n); i++) apush(p, vdbl(to_d(g.n ? rng_get(&g, i) : follow(a[i]))));
        double *q = adata(p);
        for (u32 i = 0; i < p->n; i++) sum += q[i];
        for (u32 i = 0; i < p->n; i++) q[i] /= sum, all += q[i], apush(c, vdbl(all));
        if (c->n) ((double *)adata(c))[c->n - 1] = 1.0;
        d->a = vA(p), d->c = vA(c);
        break;
    }
    }
    return r;
}

static val dist_draw(struct nat *d, val g) {
    struct type *e = targ_of(d->ty, 0);
    int tag = e && e->k == TY_PRIM ? e->tag : T_I32;
    bool f32 = tag == T_F32;
    double x;
    switch (d->i) {
    case N_uniform_int_distribution:
        return cast_num(vlong((i64)((u64)d->a.i + rnd_upto(g, (u64)d->b.i - (u64)d->a.i))), tag);
    case N_uniform_real_distribution: x = canonical(g, f32) * (d->b.d - d->a.d) + d->a.d; break;
    case N_normal_distribution: x = normal(d, g, f32) * d->b.d + d->a.d; break;
    case N_exponential_distribution:
        x = f32 ? (double)(-logf(1 - (float)canonical(g, true)) / (float)d->a.d)
                : -log(1 - canonical(g, false)) / d->a.d;
        break;
    case N_bernoulli_distribution: return vbool(canonical(g, false) < d->a.d);
    case N_geometric_distribution: {
        double l = log(1.0 - d->a.d);
        do x = floor(log(1.0 - canonical(g, false)) / l);
        while (x >= 2147483647.5);
        return mk(tag, (i64)(x + 0.49999999999999989));
    }
    case N_poisson_distribution: return mk(tag, poisson(d, g, d->a.d));
    case N_binomial_distribution: return mk(tag, binomial(d, g, d->a.i, d->b.d));
    case N_discrete_distribution: {
        struct arr *c = d->c.a;
        if (c->n < 2) return mk(tag, 0);
        double p = canonical(g, false), *q = adata(c);
        u32 lo = 0, len = c->n;
        while (len) {
            u32 h = len / 2;
            if (q[lo + h] < p) lo += h + 1, len -= h + 1;
            else len = h;
        }
        return mk(tag, lo);
    }
    default: return NOVAL;
    }
    return (val){ .t = (u8)tag, .d = f32 ? (double)(float)x : x };
}

static val random_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na;
    val w = n ? follow(a[0]) : NILV;
    if (o->type == R_RNG) {
        if (!s) return mk(o->i == N_random_device ? T_U32 : T_U64, (i64)rng_next(vobj(T_NAT, o)));
        switch (s->id) {
        case N_seed: {
            val r = rng_make((int)o->i, o->ty, a, n);
            o->p = r.na->p, o->j = r.na->j;
            return NILV;
        }
        case N_discard:
            for (i64 i = to_i(w); i > 0; i--) rng_next(vobj(T_NAT, o));
            return NILV;
        case N_min:
            return mk(T_U64, o->i == N_minstd_rand || o->i == N_minstd_rand0 || o->i == N_default_random_engine);
        case N_max: {
            u64 lo, hi;
            rng_range(vobj(T_NAT, o), &lo, &hi);
            return vsize(hi);
        }
        case N_entropy: return vdbl(32);
        }
        return NOVAL;
    }
    if (!s) {
        if (n > 1 && IS(follow(a[1]), R_DIST)) {  // with other limits this time
            val p = dist_make((int)o->i, o->ty, a + 1, 1);
            return dist_draw(p.na, a[0]);
        }
        return n ? dist_draw(o, a[0]) : NOVAL;
    }
    switch (s->id) {
    case N_a:
    case N_mean:
    case N_p:
    case N_lambda:
    case N_t: return s->id == N_p && o->i == N_binomial_distribution ? o->b : o->a;
    case N_b:
    case N_stddev: return o->b;
    case N_min: return o->i == N_uniform_int_distribution || o->i == N_uniform_real_distribution ? o->a : vint(0);
    case N_max:
        return o->i == N_uniform_int_distribution || o->i == N_uniform_real_distribution ? o->b
            : o->i == N_discrete_distribution                                            ? vint((int)o->a.a->n - 1)
                                                                                         : vdbl(INFINITY);
    case N_reset: o->j = 0; return NILV;
    case N_param:
        if (!n) return vobj(T_NAT, o);
        o->a = w.na->a, o->b = w.na->b, o->c = w.na->c;
        return NILV;
    case N_probabilities: {
        struct arr *r = acopy(o->a.a);
        r->ty = lib_type(0, "vector", (struct type *[]){ prim(T_F64) }, 1);
        return vA(r);
    }
    }
    return NOVAL;
}

// ---- regular expressions ------------------------------------------------------------------------
// regex: p the program, i the flags. sub_match (R_SUB): a the text, i and j the part of it, j < 0: did not match.
// match_results: b a list of them, behind the groups what stands in front of the match and behind it; i the number of
// groups.
static val regex_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (IS(w, R_REGEX)) return w;
    val r = nat_val(R_REGEX, hashed(t), NILV);
    if (!n) return r;
    struct str *s = to_str(w);
    int fl = n > 1 ? (int)to_i(a[1]) : 0, at = 0;
    struct rx *x = rx_new(s->s, (int)s->len, (fl & 1 ? RX_ICASE : 0) | (fl & 4 ? RX_MULTI : 0));
    const char *e = rx_error(x, &at);
    if (e) {
        static const struct {
            const char *mine;
            int code;
            const char *text;
        } t[] = {
            { "Unclosed group", 5, "Mismatched '(' and ')' in regular expression" },
            { "Unmatched closing ')'", 5, "Mismatched '(' and ')' in regular expression" },
            { "Unclosed character class", 4, "Mismatched '[' and ']' in regular expression" },
            { "Dangling meta", 10, "Invalid '?', '*', or '+' in regular expression" },
            { "Illegal character range", 8, "Invalid range in bracket expression." },
            { "Unclosed counted", 6, "Mismatched '{' and '}' in regular expression" },
            { "", 2, "Invalid escape in regular expression" },
        };
        int i = 0;
        while (strncmp(e, t[i].mine, strlen(t[i].mine))) i++;
        val v[2] = { vstr(t[i].text), vint(t[i].code) };
        struct dcl *d = find_in(cpp_std, intern("regex_error", 11));
        if (d && d->c) throw_val(cpp_make(d->c->self, NULL, v, 2, false));
        throw_new("runtime_error", "%s", t[i].text);
    }
    r.na->p = x, r.na->a = vS(s), r.na->i = fl;
    return r;
}

static val sub_new(val text, i64 from, i64 to) {
    val r = nat_val(R_SUB, TY0("ssub_match"), text);
    r.na->i = from, r.na->j = to;
    return r;
}

struct str *sub_text(struct nat *m) {
    return m->j < 0 ? str_new("", 0) : str_new(m->a.s->s + m->i, (int)(m->j - m->i));
}

// from, to: what was searched
static void match_set(struct nat *m, val text, struct rx *x, const int *cap, bool hit, i64 from, i64 to) {
    struct arr *l = arr_new(A_LIST, 0, 0);
    int n = hit ? rx_groups(x) + 1 : 0;
    for (int i = 0; i < n; i++) apush(l, sub_new(text, cap[2 * i], cap[2 * i] < 0 ? -1 : cap[2 * i + 1]));
    apush(l, sub_new(text, from, hit ? cap[0] : -1)), apush(l, sub_new(text, hit ? cap[1] : to, hit ? to : -1));
    m->b = vA(l), m->i = n, m->a = text, m->j = 0;
}

static void subject(val *a, int n, val *text, i64 *from, i64 *to, int *used)  // (text, …) or (first, last, …)

{
    val x = follow(a[0]);
    if (x.t == T_STR) {
        *text = x, *from = 0, *to = x.s->len, *used = 1;
        return;
    }
    if (x.t == T_PTR && n > 1 && follow(a[1]).t == T_PTR && x.k == AT_ELEM && x.o->kind == K_STR &&
        follow(a[1]).o == x.o) {
        *text = vS(x.s), *from = x.n, *to = follow(a[1]).n, *used = 2;
        return;
    }
    struct str *s = to_str(x);
    *text = vS(s), *from = 0, *to = s->len, *used = 1;
}

static val regex_run(int id, val *a, int n)  // regex_match, regex_search

{
    val text, m = NILV;
    i64 from, to;
    int k, cap[2 * RX_GROUPS] = { 0 };
    subject(a, n, &text, &from, &to, &k);
    if (IS(follow(a[k]), R_MATCH)) m = follow(a[k++]);
    val re = follow(a[k]);
    if (!IS(re, R_REGEX)) bad_type("a std::regex is needed here, not '%s'", type_str(cpp_type_of(re)));
    if (from) text = vS(str_new(text.s->s, (int)to));  // positions stay those of the whole text
    bool hit = re.na->p &&
        (id == N_regex_match ? rx_at(re.na->p, text.s->s, (int)to, (int)from, true, cap)
                             : rx_find(re.na->p, text.s->s, (int)to, (int)from, cap));
    if (from) text = follow(a[0]).t == T_STR ? follow(a[0]) : vS(follow(a[0]).s);
    if (m.t) match_set(m.na, text, re.na->p, cap, hit, from, to), m.na->j = from;
    return vbool(hit);
}

static void expand(struct str *o, struct nat *m, const char *f, const char *e)  // $1, $&, $$ …

{
    struct arr *l = m->b.a;
    for (; f < e; f++) {
        struct nat *s = NULL;
        if (*f == '$' && f + 1 < e) {
            f++;
            if (*f == '$') {
                str_add(o, "$", 1);
                continue;
            }
            if (*f == '&') s = RAW(l)[0].na;
            else if (*f == '`') s = RAW(l)[m->i].na;
            else if (*f == '\'') s = RAW(l)[m->i + 1].na;
            else if (isdigit((u8)*f)) {
                int k = *f - '0';
                if (f + 1 < e && isdigit((u8)f[1]) && k * 10 + f[1] - '0' < m->i) k = k * 10 + *++f - '0';
                if (k >= m->i) continue;
                s = RAW(l)[k].na;
            } else str_add(o, "$", 1), str_add(o, f, 1);
            if (s) {
                struct str *t = sub_text(s);
                str_add(o, t->s, (int)t->len);
            }
        } else str_add(o, f, 1);
    }
}

static val regex_replace(val *a, int n) {
    val out = NILV, text;
    i64 from, to, at;
    int k, cap[2 * RX_GROUPS] = { 0 };
    if (n > 4 || IS(follow(a[0]), R_INSERT) || IS(follow(a[0]), R_SITER)) out = a[0], a++, n--;
    subject(a, n, &text, &from, &to, &k);
    val re = follow(a[k]);
    struct str *f = to_str(follow(a[k + 1])), *o = str_room(text.s->len + 20);
    int fl = n > k + 2 ? (int)to_i(a[k + 2]) : 0;
    struct nat *m = nat_new(R_MATCH);
    for (at = from; at <= to && re.na->p && rx_find(re.na->p, text.s->s, (int)to, (int)at, cap);) {
        str_add(o, text.s->s + at, (int)(cap[0] - at));
        match_set(m, text, re.na->p, cap, true, at, to);
        expand(o, m, f->s, f->s + f->len);
        at = cap[1];
        if (cap[1] == cap[0]) {
            if (at < to) str_add(o, text.s->s + at, 1);
            at++;
        }
        if (fl & 64) break;
    }
    if (at < to) str_add(o, text.s->s + at, (int)(to - at));
    return out.t ? write_out(out, o) : vS(o);
}

// Iterators over all matches (R_RXIT): a the regex, b the match, c the text, i where the last match ended. Those over
// tokens: p the wanted groups (-1: what lies between the matches), x the number of the current one, a a pair of the
// regex and the match, b the token; j 2: at the rest.
static struct nat *last_match(struct nat *it) {
    val m = it->p ? RAW(it->a.a)[1] : it->b;
    return IS(m, R_MATCH) ? m.na : NULL;
}

static bool next_match(struct nat *it) {
    val re = it->p ? RAW(it->a.a)[0] : it->a;
    struct nat *was = last_match(it);
    struct str *t = it->c.s;
    i64 from = it->i;
    int cap[2 * RX_GROUPS] = { 0 };
    if (was) {
        struct nat *g = RAW(was->b.a)[0].na;
        from = it->i = g->j;
        if (g->i == g->j && from++ >= t->len) return false;
    }
    if (!re.na->p || !rx_find(re.na->p, t->s, (int)t->len, (int)from, cap)) return false;
    val m = nat_val(R_MATCH, TY0("smatch"), NILV);
    match_set(m.na, it->c, re.na->p, cap, true, it->i, t->len);
    m.na->j = 0;
    if (it->p) it->a = pair(re, m);
    else it->b = m;
    return true;
}

static bool token_now(struct nat *it) {
    struct nat *m = last_match(it);
    int g = ((int *)adata((struct arr *)it->p))[(int)it->x];
    it->b = g < 0 ? RAW(m->b.a)[m->i] : g < m->i ? RAW(m->b.a)[g] : sub_new(it->c, 0, -1);
    return true;
}

bool regex_step(struct nat *it) {
    struct arr *l = it->p;
    struct nat *was = last_match(it);
    if (!l) {
        if (next_match(it)) return true;
    } else if (it->j != 2) {
        if (was && it->x + 1 < l->n) {
            it->x++;
            return token_now(it);
        }
        it->x = 0;
        if (next_match(it)) return token_now(it);
        bool rest = false;
        for (u32 i = 0; i < l->n; i++) rest |= ((int *)adata(l))[i] < 0;
        if (rest && (it->i < it->c.s->len || !was)) {
            it->b = sub_new(it->c, it->i, it->c.s->len), it->j = 2;
            return true;
        }
    }
    it->j = 1, it->b = NILV;
    return false;
}

static val rxit_make(struct type *t, bool tokens, val *a, int n) {
    val r = nat_val(R_RXIT, hashed(t), NILV), text;
    i64 from, to;
    int k;
    if (!n) {
        r.na->j = 1;
        return r;
    }
    if (IS(follow(a[0]), R_RXIT)) return cpp_take(a[0]);
    subject(a, n, &text, &from, &to, &k);
    val re = k < n ? follow(a[k]) : NILV;
    if (!IS(re, R_REGEX)) return NOVAL;
    if (to < text.s->len) text = vS(str_new(text.s->s, (int)to));
    r.na->c = text, r.na->i = from, r.na->a = re;
    if (tokens) {
        struct arr *l = arr_new(A_LIST, T_I32, 0);
        val g = n > k + 1 ? follow(a[k + 1]) : vint(0);
        if (IS_NUM(g)) apush(l, vint(to_i(g)));
        else {
            struct rng q;
            rng_all(&q, g);
            for (i64 i = 0; i < q.n; i++) apush(l, vint(to_i(rng_get(&q, i))));
        }
        r.na->p = l, r.na->a = pair(re, NILV);
    }
    regex_step(r.na);
    return r;
}

static val match_method(struct nat *m, struct sym *s, val *a, int n) {
    struct arr *l = m->b.t ? m->b.a : NULL;
    i64 k = n && IS_NUM(follow(a[0])) ? to_i(a[0]) : 0;
    struct nat *g = l && k >= 0 && k < m->i ? RAW(l)[k].na : NULL;
    switch (s->id) {
    case N_size: return vsize((u64)m->i);
    case N_empty: return vbool(!m->i);
    case N_ready: return vbool(l != NULL);
    case N_str: return vS(g ? sub_text(g) : str_new("", 0));
    case N_length: return vlong(g && g->j >= 0 ? g->j - g->i : 0);
    case N_position: return vlong(g && g->j >= 0 ? g->i - m->j : m->a.t ? (i64)m->a.s->len - m->j : 0);
    case N_prefix:
    case N_suffix: return l ? RAW(l)[m->i + (s->id == N_suffix)] : sub_new(vstr(""), 0, -1);
    case N_begin:
    case N_cbegin: return text_begin(vobj(T_NAT, m), false);
    case N_end:
    case N_cend: return text_begin(vobj(T_NAT, m), true);
    case N_format: {
        struct str *f = to_str(follow(a[0])), *o = str_room(60);
        if (l && m->i) expand(o, m, f->s, f->s + f->len);
        return vS(o);
    }
    }
    return NOVAL;
}

static val sub_method(struct nat *m, struct sym *s, val *a, int n) {
    switch (s->id) {
    case N_str: return vS(sub_text(m));
    case N_length: return vlong(m->j < 0 ? 0 : m->j - m->i);
    case N_compare:
        return vint(n ? cmp_val(vS(sub_text(m)),
                            IS(follow(a[0]), R_SUB) ? vS(sub_text(follow(a[0]).na)) : vS(to_str(follow(a[0]))))
                      : 0);
    }
    return NOVAL;
}

// ---- paths and files ----------------------------------------------------------------------------
static struct str *ptext(val v)  // the text of a path or of something that can become one

{
    v = follow(v);
    if (v.t == T_OBJ) {
        bool ok;
        val r = cpp_conv_op(v, TY0("string"), &ok);
        if (ok) return r.s;
    }
    return IS(v, R_PATH) ? v.na->a.s : to_str(v);
}

static val path_new(const char *s, i64 n) { return nat_val(R_PATH, TY0("path"), vstrn(s, (int)n)); }
static val path_of(struct str *s) { return path_new(s->s, s->len); }
static int base_at(struct str *p)  // where the last part starts

{
    int i = (int)p->len;
    while (i > 0 && p->s[i - 1] != '/') i--;
    return i;
}

static int ext_at(struct str *p)  // where the extension starts; the end when there is none

{
    int b = base_at(p), i = (int)p->len;
    if (i - b == 2 && !memcmp(p->s + b, "..", 2)) return i;
    while (--i > b)
        if (p->s[i] == '.') return i;
    return (int)p->len;
}

static struct str *parent_of(struct str *p) {
    int i = base_at(p);
    while (i > 1 && p->s[i - 1] == '/') i--;
    if (i == 1 && p->s[0] == '/') return str_new("/", 1);
    return str_new(p->s, i);
}

static struct str *join(struct str *a, struct str *b) {
    struct str *o = str_new(a->s, (int)a->len);
    if (b->len && b->s[0] == '/') return str_new(b->s, (int)b->len);
    if (o->len && o->s[o->len - 1] != '/') str_add(o, "/", 1);
    str_add(o, b->s, (int)b->len);
    return o;
}

static struct arr *parts_of(struct str *p)  // "/", "a", "b" and "" behind a slash at the end

{
    struct arr *l = arr_new(A_LIST, 0, 0);
    u32 i = 0;
    if (p->len && p->s[0] == '/') {
        apush(l, path_new("/", 1));
        while (i < p->len && p->s[i] == '/') i++;
    }
    while (i < p->len) {
        u32 j = i;
        while (j < p->len && p->s[j] != '/') j++;
        apush(l, path_new(p->s + i, j - i));
        if (j < p->len) {
            while (j < p->len && p->s[j] == '/') j++;
            if (j == p->len) apush(l, path_new("", 0));
        }
        i = j;
    }
    return l;
}

static struct str *normal_path(struct str *p) {
    struct arr *l = parts_of(p), *k = arr_new(A_LIST, 0, 0);
    bool root = p->len && p->s[0] == '/', tail = false;
    struct str *o = str_room((int)p->len + 2);
    if (!p->len) return p;
#define PART(l, i) (RAW(l)[i].na->a.s)
    for (u32 i = root; i < l->n; i++) {
        struct str *s = PART(l, i);
        if (!s->len || !strcmp(s->s, ".")) tail = true;
        else if (!strcmp(s->s, "..") && k->n && strcmp(PART(k, k->n - 1)->s, "..")) k->n--, tail = true;
        else if (!strcmp(s->s, "..") && !k->n && root) continue;
        else apush(k, RAW(l)[i]), tail = false;
    }
    if (root) str_add(o, "/", 1);
    for (u32 i = 0; i < k->n; i++) str_fmt(o, "%s%s", i ? "/" : "", PART(k, i)->s);
    if (tail && k->n && strcmp(PART(k, k->n - 1)->s, "..")) str_add(o, "/", 1);
    if (!o->len) str_add(o, ".", 1);
    return o;
}

static struct str *relative_to(struct str *p, struct str *base) {
    struct arr *a = parts_of(p), *b = parts_of(base);
    u32 i = 0;
    int up = 0;
    if ((p->len && p->s[0] == '/') != (base->len && base->s[0] == '/')) return str_new("", 0);
    while (i < a->n && i < b->n && !strcmp(PART(a, i)->s, PART(b, i)->s)) i++;
    if (i == a->n && i == b->n) return str_new(".", 1);
    for (u32 k = i; k < b->n; k++) {
        const char *s = PART(b, k)->s;
        if (!strcmp(s, "..")) up--;
        else if (*s && strcmp(s, ".")) up++;
    }
    if (up < 0) return str_new("", 0);
    if (!up && (i == a->n || !PART(a, i)->len)) return str_new(".", 1);
    struct str *o = str_room(40);
    while (up--) str_fmt(o, "%s..", o->len ? "/" : "");
    for (; i < a->n; i++) o = join(o, PART(a, i));
    return o;
}

static val path_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na;
    struct str *p = o->a.s;
    int len = (int)p->len, b = base_at(p), e = ext_at(p);
    bool root = len && p->s[0] == '/';
    int rel = 0;
    while (rel < len && p->s[rel] == '/') rel++;
    if (is_a(o->ty, N_directory_entry)) {
        switch (s->id) {
        case N_path: return path_of(p);
        case N_exists:
        case N_is_directory:
        case N_is_regular_file:
        case N_is_symlink:
        case N_file_size:
        case N_last_write_time: {
            bool ok;
            val x[2] = { vobj(T_NAT, o), n ? a[0] : NILV };
            return text_call(s->id, SP_FS, x, n + 1, NULL, &ok);
        }
        case N_refresh: return NILV;
        }
    }
    switch (s->id) {
    case N_string:
    case N_generic_string: return vstrn(p->s, len);
    case N_native: return ref_obj(o->a);
    case N_c_str: return cstr(p, 0);
    case N_filename: return path_new(p->s + b, len - b);
    case N_stem: return path_new(p->s + b, e - b);
    case N_extension: return path_new(p->s + e, len - e);
    case N_parent_path: return path_of(parent_of(p));
    case N_root_path:
    case N_root_directory: return path_new("/", root);
    case N_root_name: return path_new("", 0);
    case N_relative_path: return path_new(p->s + rel, len - rel);
    case N_has_filename: return vbool(b < len);
    case N_has_extension: return vbool(e < len);
    case N_has_stem: return vbool(e > b);
    case N_has_parent_path: return vbool(parent_of(p)->len);
    case N_has_root_path:
    case N_has_root_directory:
    case N_is_absolute: return vbool(root);
    case N_has_relative_path: return vbool(rel < len);
    case N_is_relative: return vbool(!root);
    case N_empty: return vbool(!len);
    case N_lexically_normal: return path_of(normal_path(p));
    case N_lexically_relative: return path_of(relative_to(p, ptext(a[0])));
    case N_lexically_proximate: {
        struct str *r = relative_to(p, ptext(a[0]));
        return path_of(r->len ? r : p);
    }
    case N_compare: {
        val q = follow(a[0]);
        return vint(text_cmp(vobj(T_NAT, o), q));
    }
    case N_clear: o->a = vstr(""); return NILV;
    case N_make_preferred: return at;
    case N_append: o->a = vS(join(p, ptext(a[0]))); return at;
    case N_concat: {
        struct str *q = str_new(p->s, len), *r = ptext(a[0]);
        str_add(q, r->s, (int)r->len);
        o->a = vS(q);
        return at;
    }
    case N_remove_filename: o->a = vstrn(p->s, b); return at;
    case N_replace_filename: {
        struct str *q = str_new(p->s, b);
        o->a = vS(join(q, ptext(a[0])));
        return at;
    }
    case N_replace_extension: {
        struct str *q = str_new(p->s, e), *r = n ? ptext(a[0]) : NULL;
        if (r && r->len) str_fmt(q, "%s%s", r->s[0] == '.' ? "" : ".", r->s);
        o->a = vS(q);
        return at;
    }
    case N_begin:
    case N_end: return text_begin(at, s->id == N_end);
    }
    return NOVAL;
}

struct call {
    val *a;
    int n;
    val ec;
};

// an error goes into the error_code, or is thrown
static val fs_bad(struct call *c, const char *what, val p, val q, int e, val r) {
    if (c->ec.t) {
        val o = follow(c->ec);
        cpp_assign(c->ec, o.t == T_OBJ ? lib_class("error_code", NULL, 0) : o);
        follow(c->ec).in->f[0] = vint(e);
        return r;
    }
    val a[4], code = lib_class("error_code", NULL, 0);
    int n = 0;
    code.in->f[0] = vint(e);
    a[n++] = vstr(what);
    if (p.t) a[n++] = path_of(ptext(p));
    if (q.t) a[n++] = path_of(ptext(q));
    a[n++] = code;
    struct dcl *d = find_in(cpp_std, intern("filesystem", 10)),
               *x = d && d->c ? find_in(d->c, intern("filesystem_error", 16)) : NULL;
    if (!x || !x->c)
        throw_new("runtime_error", "filesystem error: %s: %s [%s]", what, strerror(e), p.t ? ptext(p)->s : "");
    throw_val(cpp_make(x->c->self, NULL, a, n, false));
}

static bool full_path(struct str *p, char *out)  // as far as it exists; the rest is appended

{
    char b[4096];
    struct str *q = p->len ? p : str_new(".", 1), *rest = str_new("", 0);
    for (;;) {
        if (realpath(q->s, b)) break;
        if (errno != ENOENT && errno != ENOTDIR) return false;
        struct str *up = parent_of(q), *name = str_new(q->s + base_at(q), (int)q->len - base_at(q));
        if (name->len) rest = rest->len ? join(name, rest) : name;
        if (!up->len || up->len == q->len) {
            if (!getcwd(b, sizeof b)) return false;
            break;
        }
        q = up;
    }
    struct str *r = normal_path(rest->len ? join(str_new(b, (int)strlen(b)), rest) : str_new(b, (int)strlen(b)));
    snprintf(out, 4096, "%s", r->s);
    return true;
}

static i64 remove_tree(const char *p, int *e) {
    struct stat st;
    i64 n = 0;
    if (lstat(p, &st) < 0) {
        if (errno != ENOENT) *e = errno;
        return 0;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        for (struct dirent *x; d && (x = readdir(d));) {
            if (!strcmp(x->d_name, ".") || !strcmp(x->d_name, "..")) continue;
            char *q = NULL;
            if (asprintf(&q, "%s/%s", p, x->d_name) < 0) break;
            n += remove_tree(q, e);
            free(q);
        }
        if (d) closedir(d);
    }
    if (remove(p) < 0) *e = errno;
    else n++;
    return n;
}

static int copy_file(const char *from, const char *to, bool over, bool skip, bool *did) {
    char b[1 << 15];
    struct stat s, t;
    *did = false;
    if (stat(from, &s) < 0) return errno;
    if (!S_ISREG(s.st_mode)) return S_ISDIR(s.st_mode) ? EISDIR : ENOTSUP;
    if (stat(to, &t) == 0) {
        if (skip) return 0;
        if (!over || (s.st_ino == t.st_ino && s.st_dev == t.st_dev)) return EEXIST;
    }
    FILE *i = fopen(from, "rb"), *o = i ? fopen(to, "wb") : NULL;
    int e = o ? 0 : errno;
    for (size_t n; !e && (n = fread(b, 1, sizeof b, i)) > 0;)
        if (fwrite(b, 1, n, o) != n) e = errno;
    if (i) fclose(i);
    if (o && fclose(o) && !e) e = errno;
    if (!e) chmod(to, s.st_mode & 07777), *did = true;
    return e;
}

static int copy_tree(const char *from, const char *to, int how, int depth) {
    struct stat s, t;
    bool did;
    if (stat(from, &s) < 0) return errno;
    bool there = stat(to, &t) == 0;
    if (!S_ISDIR(s.st_mode)) {
        struct str *q = str_new(to, (int)strlen(to));
        if (there && S_ISDIR(t.st_mode))
            q = join(q,
                str_new(from + base_at(str_new(from, (int)strlen(from))),
                    (int)(strlen(from) - (size_t)base_at(str_new(from, (int)strlen(from))))));
        return copy_file(from, q->s, how & 6, how & 1, &did);
    }
    if (depth && !(how & 8)) return 0;
    if (!there && mkdir(to, s.st_mode & 07777) < 0) return errno;
    DIR *d = opendir(from);
    if (!d) return errno;
    int e = 0;
    for (struct dirent *x; !e && (x = readdir(d));) {
        if (!strcmp(x->d_name, ".") || !strcmp(x->d_name, "..")) continue;
        char *p = NULL, *q = NULL;
        if (asprintf(&p, "%s/%s", from, x->d_name) < 0 || asprintf(&q, "%s/%s", to, x->d_name) < 0) break;
        e = copy_tree(p, q, how, depth + 1);
        free(p), free(q);
    }
    closedir(d);
    return e;
}

static val file_time(const struct timespec *t) {
    return time_new(
        TY0("file_clock"), dur_new(dur_type(prim(T_I64), 1, 1000000000), vlong(t->tv_sec * 1000000000ll + t->tv_nsec)));
}

static val fs_call(int id, val *a, int n, bool *ok) {
    struct call c = { a, n, NILV };
    if (n) {
        val e = follow(a[n - 1]);
        if (e.t == T_OBJ && !strcmp(e.in->c->name->s, "error_code")) {
            c.ec = a[n - 1], n--;
            e.in->f[0] = vint(0);
        }
    }
    val p = n ? a[0] : NILV, q = n > 1 ? a[1] : NILV, w = follow(p);
    if (n && w.t != T_NAT && w.t != T_OBJ && !is_text(w)) return *ok = false, NILV;
    if (sampling) switch (id) {  // only the type is wanted
        case N_exists:
        case N_is_directory:
        case N_is_regular_file:
        case N_is_empty:
        case N_is_symlink:
        case N_create_directory:
        case N_create_directories:
        case N_remove:
        case N_copy_file: return vbool(false);
        case N_file_size:
        case N_remove_all: return vsize(0);
        case N_rename:
        case N_copy:
        case N_resize_file: return NILV;
        }
    struct str *s = n ? ptext(p) : NULL;
    const char *f = s ? s->s : "";
    struct stat st = { 0 };
    int e = 0;
    char b[4096];
    switch (id) {
    case N_exists: return vbool(stat(f, &st) == 0);
    case N_is_directory: return vbool(stat(f, &st) == 0 && S_ISDIR(st.st_mode));
    case N_is_regular_file: return vbool(stat(f, &st) == 0 && S_ISREG(st.st_mode));
    case N_is_symlink: return vbool(lstat(f, &st) == 0 && S_ISLNK(st.st_mode));
    case N_file_size:
        if (stat(f, &st) < 0) e = errno;
        else if (!S_ISREG(st.st_mode)) e = S_ISDIR(st.st_mode) ? EISDIR : ENOTSUP;
        return e ? fs_bad(&c, "cannot get file size", p, NILV, e, vsize(UINT64_MAX)) : vsize((u64)st.st_size);
    case N_is_empty:
        if (stat(f, &st) < 0) return fs_bad(&c, "cannot check if file is empty", p, NILV, errno, vbool(false));
        if (S_ISDIR(st.st_mode)) {
            DIR *d = opendir(f);
            int k = 0;
            for (struct dirent *x; d && (x = readdir(d));) k += strcmp(x->d_name, ".") && strcmp(x->d_name, "..");
            if (d) closedir(d);
            return vbool(!k);
        }
        return vbool(!st.st_size);
    case N_create_directory:
        if (mkdir(f, 0777) == 0) return vbool(true);
        e = errno;
        return e == EEXIST && stat(f, &st) == 0 && S_ISDIR(st.st_mode)
            ? vbool(false)
            : fs_bad(&c, "cannot create directory", p, NILV, e, vbool(false));
    case N_create_directories: {
        bool made = false;
        for (u32 i = 1; i <= s->len && !e; i++) {
            if (i < s->len && s->s[i] != '/') continue;
            snprintf(b, sizeof b, "%.*s", (int)i, f);
            if (stat(b, &st) == 0) e = S_ISDIR(st.st_mode) ? 0 : ENOTDIR;
            else if (mkdir(b, 0777) < 0) e = errno;
            else made = true;
        }
        return e ? fs_bad(&c, "cannot create directories", p, NILV, e, vbool(false)) : vbool(made);
    }
    case N_remove:
        if (remove(f) == 0) return vbool(true);
        return errno == ENOENT ? vbool(false) : fs_bad(&c, "cannot remove", p, NILV, errno, vbool(false));
    case N_remove_all: {
        i64 k = remove_tree(f, &e);
        return e ? fs_bad(&c, "cannot remove all", p, NILV, e, vsize(UINT64_MAX)) : vsize((u64)k);
    }
    case N_rename: return rename(f, ptext(q)->s) < 0 ? fs_bad(&c, "cannot rename", p, q, errno, NILV) : NILV;
    case N_copy:
        e = copy_tree(f, ptext(q)->s, n > 2 ? (int)to_i(a[2]) : 0, 0);
        return e ? fs_bad(&c, "cannot copy", p, q, e, NILV) : NILV;
    case N_copy_file: {
        int how = n > 2 ? (int)to_i(a[2]) : 0;
        bool did;
        e = copy_file(f, ptext(q)->s, how & 6, how & 1, &did);
        return e ? fs_bad(&c, "cannot copy file", p, q, e, vbool(false)) : vbool(did);
    }
    case N_current_path:
        if (n) return chdir(f) < 0 ? fs_bad(&c, "cannot set current path", NILV, NILV, errno, NILV) : NILV;
        return getcwd(b, sizeof b) ? path_new(b, (i64)strlen(b))
                                   : fs_bad(&c, "cannot get current path", NILV, NILV, errno, path_new("", 0));
    case N_absolute:
        if (!s->len) return fs_bad(&c, "cannot make absolute path", p, NILV, EINVAL, path_new("", 0));
        return getcwd(b, sizeof b) ? path_of(join(str_new(b, (int)strlen(b)), s)) : path_of(s);
    case N_canonical:
        return realpath(f, b) ? path_new(b, (i64)strlen(b))
                              : fs_bad(&c, "cannot make canonical path", p, NILV, errno, path_new("", 0));
    case N_weakly_canonical:
        return full_path(s, b) ? path_new(b, (i64)strlen(b))
                               : fs_bad(&c, "cannot make canonical path", p, NILV, errno, path_new("", 0));
    case N_relative: {
        char d[4096];
        if (!full_path(s, b) || !full_path(n > 1 ? ptext(q) : str_new(".", 1), d))
            return fs_bad(&c, "cannot make canonical path", p, NILV, errno, path_new("", 0));
        return path_of(relative_to(str_new(b, (int)strlen(b)), str_new(d, (int)strlen(d))));
    }
    case N_temp_directory_path: {
        const char *t = getenv("TMPDIR");
        t = t && *t ? t : "/tmp";
        return path_new(t, (i64)strlen(t));
    }
    case N_last_write_time:
        if (n > 1) {
            i64 ns = IS(follow(q), R_TIME) ? dur_ns(follow(q).na->a) : 0;
            struct timespec t[2] = { { 0, UTIME_OMIT }, { ns / 1000000000, ns % 1000000000 } };
            return utimensat(AT_FDCWD, f, t, 0) < 0 ? fs_bad(&c, "cannot set file time", p, NILV, errno, NILV) : NILV;
        }
        return stat(f, &st) < 0 ? fs_bad(&c, "cannot get file time", p, NILV, errno, file_time(&st.st_mtim))
                                : file_time(&st.st_mtim);
    case N_resize_file: return truncate(f, to_i(q)) < 0 ? fs_bad(&c, "cannot resize file", p, NILV, errno, NILV) : NILV;
    case N_space: {
        struct statvfs v;
        if (statvfs(f, &v) < 0) return fs_bad(&c, "cannot get free space", p, NILV, errno, NILV);
        val x[3] = { vsize(v.f_blocks * v.f_frsize), vsize(v.f_bfree * v.f_frsize), vsize(v.f_bavail * v.f_frsize) };
        struct dcl *d = find_in(cpp_std, intern("filesystem", 10)),
                   *y = d && d->c ? find_in(d->c, intern("space_info", 10)) : NULL;
        return y ? cpp_make(y->c->self, NULL, x, 3, true) : NILV;
    }
    }
    *ok = false;
    return NILV;
}

static void read_dir(struct arr *l, struct arr *depth, struct str *p, int d, bool all, int *e) {
    DIR *f = opendir(p->s);
    if (!f) {
        if (!d) *e = errno;
        return;
    }
    for (struct dirent *x; (x = readdir(f));) {
        if (!strcmp(x->d_name, ".") || !strcmp(x->d_name, "..")) continue;
        struct str *q = join(p, str_new(x->d_name, (int)strlen(x->d_name)));
        struct stat st;
        apush(l, nat_val(R_PATH, TY0("directory_entry"), vS(q))), apush(depth, vint(d));
        if (all && lstat(q->s, &st) == 0 && S_ISDIR(st.st_mode)) read_dir(l, depth, q, d + 1, true, e);
    }
    closedir(f);
}

// R_DIR: a all entries, i the current one, b how deep they are
static val dir_make(struct type *t, bool all, val *a, int n) {
    val r = nat_val(R_DIR, hashed(t), NILV);
    struct arr *l = arr_new(A_LIST, 0, 0), *d = arr_new(A_LIST, T_I32, 0);
    struct call c = { a, n, NILV };
    int e = 0;
    if (n && IS(follow(a[0]), R_DIR)) return cpp_take(a[0]);
    if (n > 1 && follow(a[n - 1]).t == T_OBJ) c.ec = a[n - 1];
    l->ty = lib_type(0, "vector", (struct type *[]){ TY0("directory_entry") }, 1);
    r.na->a = vA(l), r.na->b = vA(d);
    if (n && !sampling) read_dir(l, d, ptext(a[0]), 0, all, &e);
    if (e)
        fs_bad(&c,
            all ? "recursive directory iterator cannot open directory" : "directory iterator cannot open directory",
            a[0], NILV, e, NILV);
    return r;
}

// ---- bits, numbers and text ---------------------------------------------------------------------
static val byte_order(val v, struct type *to)  // the same bytes as another type

{
    val x = follow(v), r = zero_of(to), p = { .t = T_PTR, .k = AT_SLOT, .p = &x },
        q = { .t = T_PTR, .k = AT_SLOT, .p = &r };
    int al;
    i64 n = type_size(to, &al);
    if (x.t == T_ARR) p = (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o };
    else if (x.t == T_OBJ) p = ptr_to(x, x.in->c);
    if (r.t == T_ARR) q = (val){ .t = T_PTR, .k = AT_ELEM, .o = r.o };
    else if (r.t == T_OBJ) q = ptr_to(r, r.in->c);
    struct str *b = bytes_of(p, n);
    put_bytes(q, (u8 *)b->s, b->len);
    return r;
}

static val char_result(const char *type, val at, int e) {
    val a[2] = { at, errc(e) };
    return lib_class(type, a, 2);
}

static val from_chars(val *a, int n) {
    val first = follow(a[0]), last = follow(a[1]), to = a[2];
    if (first.t == T_ARR) first = (val){ .t = T_PTR, .k = AT_ELEM, .o = first.o };
    struct str *s = bytes_of(first, it_diff(first, last));
    int tag = follow(to).t;
    const char *p = s->s;
    if (IS_FLT(follow(to))) {
        int how = n > 3 ? (int)to_i(a[3]) : 3;
        char *e, *t = (char *)p;
        double d = 0;
        if (*p == '-' ? isspace((u8)p[1]) || p[1] == '+' : isspace((u8)*p) || *p == '+')
            return char_result("from_chars_result", first, EINVAL);
        if (how == 4) {
            char *b = NULL;
            bool neg = *p == '-';
            if (asprintf(&b, "%s0x%s", neg ? "-" : "", p + neg) >= 0)
                d = strtod(b, &e), t = (char *)p + (e - b > 2 + neg ? e - b - 2 : 0), free(b);
        } else {
            size_t k = strcspn(p, "xX");  // no hexadecimal numbers here
            char *b = strndup(p, how == 2 ? MIN(k, strcspn(p, "eE")) : k);
            errno = 0, d = tag == T_F32 ? (double)strtof(b, &e) : strtod(b, &e), t = (char *)p + (e - b);
            free(b);
        }
        if (t == p) return char_result("from_chars_result", first, EINVAL);
        if (errno == ERANGE) return errno = 0, char_result("from_chars_result", it_inc(first, t - p), ERANGE);
        cpp_assign(to, (val){ .t = (u8)tag, .d = d });
        return char_result("from_chars_result", it_inc(first, t - p), 0);
    }
    int base = n > 3 ? (int)to_i(a[3]) : 10, k = 0, bits = tag_size[tag] * 8;
    bool sig = tag <= T_I64, neg = sig && *p == '-', over = false;
    u64 x = 0, most = sig ? (1ull << (bits - 1)) - !neg : bits == 64 ? UINT64_MAX : (1ull << bits) - 1;
    for (k = neg; p[k]; k++) {
        int d = isdigit((u8)p[k]) ? p[k] - '0' : isalpha((u8)p[k]) ? tolower(p[k]) - 'a' + 10 : 99;
        if (d >= base) break;
        if (x > (most - (u64)d) / (u64)base) over = true;
        x = x * (u64)base + (u64)d;
    }
    if (k == neg) return char_result("from_chars_result", first, EINVAL);
    if (over) return char_result("from_chars_result", it_inc(first, k), ERANGE);
    cpp_assign(to, mk(tag, neg ? (i64)-x : (i64)x));
    return char_result("from_chars_result", it_inc(first, k), 0);
}

static val to_chars(val *a, int n) {
    val first = follow(a[0]), last = follow(a[1]), v = follow(a[2]);
    struct str *o = str_room(60);
    if (first.t == T_ARR) first = (val){ .t = T_PTR, .k = AT_ELEM, .o = first.o };
    if (IS_FLT(v)) {
        int how = n > 3 ? (int)to_i(a[3]) : 0, prec = n > 4 ? (int)to_i(a[4]) : -1, e10;
        bool f32 = v.t == T_F32;
        char d[40];
        if (!how || (how == 3 && prec < 0) || !isfinite(v.d)) shortest_text(o, v.d, f32, false);
        else if (how == 4) {
            struct fspec s = { .fill = " ", .type = 'a', .prec = prec };
            f_float(o, &s, v.d, f32);
        } else if (prec >= 0) str_fmt(o, how == 1 ? "%.*e" : how == 2 ? "%.*f" : "%.*g", prec, v.d);
        else {
            int k = shortest(fabs(v.d), f32, d, &e10);
            while (k > 1 && d[k - 1] == '0') k--;
            if (how == 1) str_fmt(o, "%.*e", k - 1, v.d);
            else str_fmt(o, "%.*f", MAX(k - 1 - e10, 0), v.d);
        }
    } else {
        u64 base = n > 3 ? (u64)to_i(a[3]) : 10;
        bool neg = v.t <= T_I64 && v.i < 0;
        u64 u = neg ? 0 - (u64)v.i : v.u;
        char d[70];
        int k = 70;
        do d[--k] = "0123456789abcdefghijklmnopqrstuvwxyz"[u % base];
        while (u /= base);
        if (neg) d[--k] = '-';
        str_add(o, d + k, 70 - k);
    }
    if ((i64)o->len > it_diff(first, last)) return char_result("to_chars_result", last, EOVERFLOW);
    put_back_text(first, o->s, o->len, false);
    return char_result("to_chars_result", it_inc(first, o->len), 0);
}

static bool bit_call(int id, struct node *site, val *a, int n, val *r) {
    if (!n) return false;
    val x = follow(a[0]), y = n > 1 ? follow(a[1]) : NILV;
    if (x.t > T_FLT || (y.t && y.t > T_FLT)) return false;
    int bits = tag_size[x.t] * 8;
    u64 all = bits == 64 ? UINT64_MAX : (1ull << bits) - 1, u = x.u & all;
    struct type *t = call_targ(site, 0);
#define WIDE(v) ((v).t >= T_U8 && (v).t <= T_U64 ? (i128)(v).u : (i128)(v).i)
    switch (id) {
    case N_popcount: return *r = vint(__builtin_popcountll(u)), true;
    case N_has_single_bit: return *r = vbool(u && !(u & (u - 1))), true;
    case N_bit_width: return *r = vint(u ? 64 - __builtin_clzll(u) : 0), true;
    case N_bit_floor: return *r = mk(x.t, u ? (i64)(1ull << (63 - __builtin_clzll(u))) : 0), true;
    case N_bit_ceil: return *r = mk(x.t, u <= 1 ? 1 : (i64)(1ull << (64 - __builtin_clzll(u - 1)))), true;
    case N_countl_zero: return *r = vint(u ? __builtin_clzll(u) - (64 - bits) : bits), true;
    case N_countl_one: u = ~u & all; return *r = vint(u ? __builtin_clzll(u) - (64 - bits) : bits), true;
    case N_countr_zero: return *r = vint(u ? __builtin_ctzll(u) : bits), true;
    case N_countr_one: u = ~u & all; return *r = vint(u ? __builtin_ctzll(u) : bits), true;
    case N_rotl:
    case N_rotr: {
        int k = (int)(((id == N_rotl ? to_i(y) : -to_i(y)) % bits + bits) % bits);
        return *r = cast_num(vlong((i64)(k ? (u << k | u >> (bits - k)) & all : u)), x.t), true;
    }
    case N_byteswap: return *r = cast_num(vlong((i64)(__builtin_bswap64(u) >> (64 - bits))), x.t), true;
    case N_bit_cast: return t && t->k == TY_PRIM && IS_NUM(x) ? *r = byte_order(x, t), true : false;
    case N_to_underlying: {
        struct cls *c = x.x ? classes[x.x - 1] : NULL;
        int tag = c && CC(c)->etag ? CC(c)->etag : x.t;
        x.x = 0;
        return *r = cast_num(x, tag), true;
    }
    case N_in_range: {
        if (!t || t->k != TY_PRIM) return false;
        int b = tag_size[t->tag] * 8;
        bool sig = t->tag <= T_I64;
        i128 v = WIDE(x), lo = sig ? -((i128)1 << (b - 1)) : 0, hi = ((i128)1 << (sig ? b - 1 : b)) - 1;
        return *r = vbool(v >= lo && v <= hi), true;
    }
    case N_unreachable: misuse("std::unreachable() was reached");
    }
    if (n < 2) return false;
    i128 p = WIDE(x), q = WIDE(y);
    switch (id) {
    case N_cmp_equal: return *r = vbool(p == q), true;
    case N_cmp_not_equal: return *r = vbool(p != q), true;
    case N_cmp_less: return *r = vbool(p < q), true;
    case N_cmp_greater: return *r = vbool(p > q), true;
    case N_cmp_less_equal: return *r = vbool(p <= q), true;
    case N_cmp_greater_equal: return *r = vbool(p >= q), true;
    case N_add_sat:
    case N_sub_sat:
    case N_mul_sat: {
        bool sig = x.t <= T_I64;
        i128 v = id == N_add_sat ? p + q
            : id == N_sub_sat    ? p - q
                                 : p * q,
             lo = sig ? -((i128)1 << (bits - 1)) : 0, hi = ((i128)1 << (sig ? bits - 1 : bits)) - 1;
        if (id == N_mul_sat && p && (v / p != q || (bits == 64 && !sig && (u128)p > (u128)hi / (u128)MAX(q, 1))))
            v = (p < 0) != (q < 0) ? lo : hi;
        return *r = mk(x.t, (i64)(v < lo ? lo : v > hi ? hi : v)), true;
    }
    case N_lerp: {
        if (n < 3) return false;
        double s = to_d(x), e = to_d(y), k = to_d(follow(a[2])), z;
        if ((s <= 0 && e >= 0) || (s >= 0 && e <= 0)) z = k * e + (1 - k) * s;
        else if (k == 1) z = e;
        else z = s + k * (e - s), z = (k > 1) == (e > s) ? (e < z ? z : e) : (e > z ? z : e);
        return *r = x.t == T_F32 && y.t == T_F32 ? (val){ .t = T_F32, .d = (double)(float)z } : vdbl(z), true;
    }
    }
    return false;
}

static val literal(val v, const char *s)  // 5ms, "text"s

{
    v = follow(v);
    if (is_text(v)) {
        struct str *t = to_str(v);
        val r = vstrn(t->s, (int)t->len);
        if (!strcmp(s, "sv")) r.s->h.flag = 2;
        else if (strcmp(s, "s")) return NOVAL;
        return r;
    }
    static const struct {
        const char *s;
        i64 n, d;
    } l[] = { { "ns", 1, 1000000000 }, { "us", 1, 1000000 }, { "ms", 1, 1000 }, { "s", 1, 1 }, { "min", 60, 1 },
        { "h", 3600, 1 } };
    for (int i = 0; i < LEN(l); i++)
        if (!strcmp(l[i].s, s)) return dur_new(dur_type(prim(IS_FLT(v) ? T_F64 : T_I64), l[i].n, l[i].d), v);
    if (!strcmp(s, "y") || !strcmp(s, "d")) {
        struct dcl *c = find_in(cpp_std, intern("chrono", 6)),
                   *d = c && c->c ? find_in(c->c, *s == 'y' ? intern("year", 4) : intern("day", 3)) : NULL;
        v = *s == 'y' ? cast_num(v, T_I32) : cast_num(v, T_U32);
        if (d && d->c) return cpp_make(d->c->self, NULL, &v, 1, false);
    }
    return NOVAL;
}

// ---- what the other files call ------------------------------------------------------------------
val text_call(int id, int space, val *a, int n, struct node *site, bool *ok) {
    val x = n ? follow(a[0]) : NILV, r;
    *ok = true;
    if (space == SP_FS) return fs_call(id, a, n, ok);
    if (id == N_udl && n > 1) {
        r = literal(a[0], to_str(follow(a[1]))->s);
        return r.t == T_TAGS ? (*ok = false, NILV) : r;
    }
    switch (id) {
    case N_duration_cast:
    case N_time_point_cast:
    case N_floor:
    case N_ceil:
    case N_round:
    case N_abs: return chrono_call(id, call_targ(site, 0), a, n, ok);
    case N_format:
    case N_format_to:
    case N_format_to_n:
    case N_formatted_size:
    case N_vformat:
    case N_vformat_to:
    case N_make_format_args:
    case N_print:
    case N_println: return format_call(id, a, n, ok);
    case N_regex_match:
    case N_regex_search:
        if (n >= 2) return regex_run(id, a, n);
        break;
    case N_regex_replace:
        if (n >= 3) return regex_replace(a, n);
        break;
    case N_from_chars:
        if (n >= 3) return from_chars(a, n);
        break;
    case N_to_chars:
        if (n >= 3) return to_chars(a, n);
        break;
    case N_generate_canonical: {
        struct type *t = call_targ(site, 0);
        bool f32 = t && t->k == TY_PRIM && t->tag == T_F32;
        return (val){ .t = f32 ? T_F32 : T_F64, .d = canonical(a[0], f32) };
    }
    case N_getpid: return vint(getpid());
    case N_assume: return NILV;
    case N_unreachable: misuse("std::unreachable() was reached");
    case N_bit_cast:
        if (call_targ(site, 0) && n && !(IS_NUM(x) && call_targ(site, 0)->k == TY_PRIM))
            return byte_order(x, call_targ(site, 0));
        break;
    case N_is_eq:
    case N_is_neq:
    case N_is_lt:
    case N_is_gt:
    case N_is_lteq:
    case N_is_gteq: {
        if (!n) break;
        int c = order_of(x);
        bool none = c > 1 || c < -1;
        return vbool(id == N_is_eq ? c == 0
                : id == N_is_neq   ? c != 0
                : none             ? false
                : id == N_is_lt    ? c < 0
                : id == N_is_gt    ? c > 0
                : id == N_is_lteq  ? c <= 0
                                   : c >= 0);
    }
    case N_strong_order:
    case N_weak_order:
    case N_partial_order:
        if (n == 2) return cpp_oper2(E_CMP3, a[0], a[1]);
        break;
    }
    if (bit_call(id, site, a, n, &r)) return r;
    *ok = false;
    return NILV;
}

val text_method(val at, struct sym *s, val *a, int n, struct node *site) {
    struct nat *o = follow(at).na;
    val w = n ? follow(a[0]) : NILV;
    (void)site;
    switch (o->type) {
    case R_RNG:
    case R_DIST: return random_method(at, s, a, n);
    }
    if (!s) return NOVAL;
    switch (o->type) {
    case R_MATCH: return match_method(o, s, a, n);
    case R_SUB: return sub_method(o, s, a, n);
    case R_PATH: return path_method(at, s, a, n);
    case R_DUR:
        if (s->id == N_count) return count_of(o);
        break;
    case R_TIME:
        if (s->id == N_time_since_epoch) return dur_new(o->a.na->ty, count_of(o->a.na));
        break;
    case R_TYPE: {
        const char *m = mangled(o->p);
        switch (s->id) {
        case N_name: return cstr(str_new(m, (int)strlen(m)), 0);
        case N_hash_code: return vsize(more_hash(vobj(T_NAT, o)));
        case N_before: return vbool(IS(w, R_TYPE) && text_cmp(vobj(T_NAT, o), w) < 0);
        }
        break;
    }
    case R_REGEX:
        switch (s->id) {
        case N_mark_count: return mk(T_U32, o->p ? rx_groups(o->p) : 0);
        case N_flags: return vint(o->i);
        case N_assign: {
            val r = regex_make(o->ty, a, n);
            o->p = r.na->p, o->a = r.na->a, o->i = r.na->i;
            return at;
        }
        }
        break;
    case R_CTX:
        switch (s->id) {
        case N_begin: return (val){ .t = T_PTR, .k = AT_ELEM, .n = (u32)o->i, .o = o->b.o };
        case N_end: return (val){ .t = T_PTR, .k = AT_ELEM, .n = (u32)o->j, .o = o->b.o };
        case N_advance_to:
            if (w.t == T_PTR && w.o == o->b.o) o->i = w.n;
            else o->a = w;
            return NILV;
        case N_out: return cpp_take(ref_obj(o->a));
        }
        break;
    case R_DIR:
        switch (s->id) {
        case N_depth: return o->i < o->b.a->n ? aget(o->b.a, (u32)o->i) : vint(0);
        case N_disable_recursion_pending:
        case N_pop: {
            int d = o->i < o->b.a->n ? (int)aget(o->b.a, (u32)o->i).i : 0;
            u32 k = (u32)o->i + 1;
            while (k < o->b.a->n && (s->id == N_pop ? aget(o->b.a, k).i >= d : aget(o->b.a, k).i > d))
                adel(o->a.a, k, 1), adel(o->b.a, k, 1);
            if (s->id == N_pop) o->i = k;
            return NILV;
        }
        }
        break;
    }
    return NOVAL;
}

val text_make(struct type *t, int id, val *a, int n) {
    val w = n ? follow(a[0]) : NILV, r;
    switch (id) {
    case N_duration: return dur_make(t, a, n);
    case N_time_point:
    case N_file_time_type: {
        struct type *clock = targ_of(t, 0) ? t->arg[0]
            : IS(w, R_TIME)                ? w.na->ty->arg[0]
                                           : TY0(id == N_file_time_type ? "file_clock" : "system_clock"),
                    *d = targ_of(t, 1);
        if (!d) d = IS(w, R_TIME) && !t->narg ? w.na->a.na->ty : dur_type(prim(T_I64), 1, 1000000000);
        if (!n) return time_new(clock, dur_new(d, vint(0)));
        if (w.t == T_OBJ) {
            bool ok;
            w = follow(cpp_conv_op(w,
                lib_type(0, "time_point", (struct type *[]){ TY0("system_clock"), dur_type(prim(T_I64), 86400, 1) }, 2),
                &ok));
            if (!ok) return NOVAL;
        }
        if (IS(w, R_TIME)) w = w.na->a;
        return IS(w, R_DUR) ? time_new(clock, dur_cast(w.na, d)) : NOVAL;
    }
    case N_mt19937:
    case N_mt19937_64:
    case N_random_device:
    case N_default_random_engine:
    case N_minstd_rand:
    case N_minstd_rand0: return rng_make(id, t, a, n);
    case N_uniform_int_distribution:
    case N_uniform_real_distribution:
    case N_normal_distribution:
    case N_bernoulli_distribution:
    case N_discrete_distribution:
    case N_poisson_distribution:
    case N_exponential_distribution:
    case N_binomial_distribution:
    case N_geometric_distribution: return dist_make(id, t, a, n);
    case N_regex: return regex_make(t, a, n);
    case N_smatch:
    case N_cmatch: return IS(w, R_MATCH) ? cpp_take(a[0]) : nat_val(R_MATCH, hashed(t), NILV);
    case N_ssub_match: return IS(w, R_SUB) ? cpp_take(a[0]) : sub_new(vstr(""), 0, -1);
    case N_sregex_iterator:
    case N_cregex_iterator: return rxit_make(t, false, a, n);
    case N_sregex_token_iterator:
    case N_cregex_token_iterator: return rxit_make(t, true, a, n);
    case N_type_index:
        if (IS(w, R_TYPE)) return r = nat_val(R_TYPE, hashed(t), NILV), r.na->p = w.na->p, r;
        break;
    case N_path:
        if (!n) return path_new("", 0);
        if (n == 1 && (IS(w, R_PATH) || is_text(w) || w.t == T_OBJ)) return path_of(ptext(w));
        r = cpp_make(TY0("string"), NULL, a, n, false);
        return path_of(r.s);
    case N_directory_entry: return nat_val(R_PATH, hashed(t), n ? vS(ptext(w)) : vstr(""));
    case N_directory_iterator:
    case N_recursive_directory_iterator: return dir_make(t, id == N_recursive_directory_iterator, a, n);
    case N_system_clock:
    case N_steady_clock:
    case N_high_resolution_clock: return nat_val(R_NONE, hashed(t), NILV);
    }
    return NOVAL;
}

val text_static(struct type *t, int id, struct sym *s, val *a, int n) {
    switch (id) {
    case N_system_clock:
    case N_steady_clock:
    case N_high_resolution_clock: {
        struct type *clock = TY0(id == N_steady_clock ? "steady_clock" : "system_clock"),
                    *ns = dur_type(prim(T_I64), 1, 1000000000);
        switch (s->id) {
        case N_now: return time_new(clock, dur_new(ns, vlong(clock_ns(id == N_steady_clock))));
        case N_to_time_t: {
            i64 t = dur_ns(follow(a[0]).na->a);
            return vlong(t / 1000000000 - (t % 1000000000 < 0));
        }
        case N_from_time_t: return time_new(clock, dur_new(ns, vlong(to_i(a[0]) * 1000000000)));
        case N_is_steady: return vbool(id == N_steady_clock);
        }
        break;
    }
    case N_duration:
    case N_time_point: {
        struct type *d = id == N_duration ? t : targ_of(t, 1) ? t->arg[1] : dur_type(prim(T_I64), 1, 1000000000);
        val r = NILV;
        if (s->id == N_zero) r = dur_new(d, vint(0));
        else if (s->id == N_min || s->id == N_max) {
            struct type *rep = d->narg ? d->arg[0] : prim(T_I64);
            r = dur_new(d,
                std_static(lib_type(0, "numeric_limits", &rep, 1),
                    s->id == N_min && flt_rep(d) ? intern("lowest", 6) : s, NULL, 0, true));
        }
        return !r.t ? NOVAL : id == N_duration ? r : time_new(targ_of(t, 0), r);
    }
    case N_mt19937:
    case N_mt19937_64:
    case N_default_random_engine:
    case N_minstd_rand:
    case N_minstd_rand0:
    case N_random_device: {
        u64 lo, hi;
        rng_range(rng_make(id == N_random_device ? N_mt19937 : id, t, NULL, 0), &lo, &hi);
        int tag = id == N_random_device ? T_U32 : T_U64;
        if (s->id == N_min || s->id == N_max) return mk(tag, (i64)(s->id == N_min ? lo : hi));
        if (s->id == N_default_seed) return mk(T_U64, id == N_mt19937 || id == N_mt19937_64 ? 5489 : 1);
        break;
    }
    case N_path:
        if (s->id == N_preferred_separator) return mk(T_CHAR, '/');
        break;
    }
    (void)n;
    return NOVAL;
}

val text_attr(struct nat *o, struct sym *s) {
    if (o->type == R_SUB) switch (s->id) {
        case N_matched: return vbool(o->j >= 0);
        case N_first: return cstr(o->a.s, (u32)(o->j < 0 ? o->a.s->len : o->i));
        case N_second: return cstr(o->a.s, (u32)(o->j < 0 ? o->a.s->len : o->j));
        }
    return NOVAL;
}

val text_get(val v)  // *v

{
    val o = follow(v);
    if (!IS(o, R_DIR)) return NOVAL;
    if (o.na->i >= o.na->a.a->n)
        return sampling ? nat_val(R_PATH, TY0("directory_entry"), vstr(""))
                        : (misuse("the end of a directory iterator was used"), NILV);
    return ref_obj(RAW(o.na->a.a)[o.na->i]);
}

val text_begin(val v, bool end) {
    val o = follow(v);
    if (o.t != T_NAT) return NOVAL;
    val p = { .t = T_PTR, .k = AT_ELEM };
    switch (o.na->type) {
    case R_MATCH:
        if (!o.na->b.t) o.na->b = vA(arr_new(A_LIST, 0, 0));
        p.o = o.na->b.o, p.n = end ? (u32)o.na->i : 0;
        return p;
    case R_DIR: p.o = o.na->a.o, p.n = end ? o.na->a.a->n : (u32)o.na->i; return p;
    case R_PATH: {
        struct arr *l;
        if (!o.na->c.t)
            l = parts_of(o.na->a.s), l->ty = lib_type(0, "vector", (struct type *[]){ TY0("path") }, 1),
            o.na->c = vA(l);
        p.o = o.na->c.o, p.n = end ? o.na->c.a->n : 0;
        return p;
    }
    }
    return NOVAL;
}

bool text_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    if (IS(x, R_DUR) || IS(x, R_TIME) || IS(y, R_DUR) || IS(y, R_TIME)) return dur_oper(op, x, y, r);
    if (IS(x, R_SUB) || IS(y, R_SUB)) {
        if (!y.t) return false;
        return *r = cpp_oper2(op, IS(x, R_SUB) ? vS(sub_text(x.na)) : a, IS(y, R_SUB) ? vS(sub_text(y.na)) : b), true;
    }
    if (IS(x, R_MATCH) && op == E_INDEX) {
        i64 k = to_i(y);
        return *r = x.na->b.t && k >= 0 && k < x.na->i ? ref_obj(RAW(x.na->b.a)[k]) : sub_new(vstr(""), 0, -1), true;
    }
    if (IS(x, R_PATH) || IS(y, R_PATH)) {
        if (op == E_DIV) return *r = path_of(join(ptext(x), ptext(y))), true;
        if (op == E_DIV << 8) return x.na->a = vS(join(ptext(x), ptext(y))), x.na->c = NILV, *r = a, true;
        if (op == E_ADD << 8) {
            struct str *s = str_new(x.na->a.s->s, (int)x.na->a.s->len), *t = y.t == T_CHAR ? NULL : ptext(y);
            char c = (char)y.i;
            str_add(s, t ? t->s : &c, t ? (int)t->len : 1);
            return x.na->a = vS(s), x.na->c = NILV, *r = a, true;
        }
        if (op >= E_LT && op <= E_CMP3 && (IS(x, R_PATH) || is_text(x)) && (IS(y, R_PATH) || is_text(y)))
            return *r = compare(op, vint(text_cmp(x, y)), vint(0)), true;
        return false;
    }
    if (IS(x, R_DIR)) {
        switch (op) {
        case E_INCPRE:
        case E_INCPOST: x.na->i++; return *r = a, true;
        case E_EQ:
        case E_NE: {
            if (!IS(y, R_DIR)) return false;
            bool e = x.na->i >= x.na->a.a->n, f = y.na->i >= y.na->a.a->n;
            return *r = vbool((e == f && (e || (x.na->a.o == y.na->a.o && x.na->i == y.na->i))) == (op == E_EQ)), true;
        }
        }
        return false;
    }
    if (IS(x, R_RNG) && IS(y, R_RNG) && (op == E_EQ || op == E_NE)) {
        bool same = x.na->i == y.na->i && x.na->j == y.na->j &&
            (!x.na->p || !memcmp(TW(x.na)->x, TW(y.na)->x, sizeof(struct twister) - offsetof(struct twister, x))) &&
            (!x.na->p || TW(x.na)->at == TW(y.na)->at);
        return *r = vbool(same == (op == E_EQ)), true;
    }
    return false;
}

int text_cmp(val a, val b) {
    val x = follow(a), y = follow(b), r;
    if (IS(x, R_SUB)) x = vS(sub_text(x.na));
    if (IS(y, R_SUB)) y = vS(sub_text(y.na));
    if ((IS(x, R_DUR) || IS(x, R_TIME)) && dur_oper(E_LT, x, y, &r)) {
        if (truthy(r)) return -1;
        dur_oper(E_LT, y, x, &r);
        return truthy(r);
    }
    if (IS(x, R_PATH) || IS(y, R_PATH)) {  // part by part
        struct arr *p = parts_of(ptext(x)), *q = parts_of(ptext(y));
        for (u32 i = 0; i < p->n && i < q->n; i++) {
            int c = strcmp(PART(p, i)->s, PART(q, i)->s);
            if (c) return c < 0 ? -1 : 1;
        }
        return p->n < q->n ? -1 : p->n > q->n;
    }
    if (IS(x, R_TYPE) && IS(y, R_TYPE)) {
        if (x.na->p == y.na->p) return 0;
        int c = strcmp(mangled(x.na->p), mangled(y.na->p));
        return c < 0 ? -1 : 1;
    }
    if (x.t != T_NAT && y.t != T_NAT) return cmp_val(x, y);
    if (IS(x, R_NONE) && IS(y, R_NONE)) return 0;
    bad_type("no match for 'operator==' or 'operator<' (operand types are '%s' and '%s')", type_str(cpp_type_of(a)),
        type_str(cpp_type_of(b)));
}

bool text_out(struct str *o, val v) {
    if (v.t != T_NAT) return false;
    switch (v.na->type) {
    case R_DUR: return dur_text(o, v);
    case R_TIME: time_text(o, v); return true;
    case R_PATH: str_add(o, v.na->a.s->s, (int)v.na->a.s->len); return true;
    case R_SUB: {
        struct str *s = sub_text(v.na);
        str_add(o, s->s, (int)s->len);
        return true;
    }
    }
    return false;
}

int text_fits(val v, struct type *t) {
    int id = t->name->id;
    struct type *from, *to;
    switch (id) {
    case N_duration:
    case N_time_point:
        if (v.t == T_OBJ && id == N_time_point) {
            bool ok, was = sampling;
            sampling = true, cpp_conv_op(v, t, &ok), sampling = was;
            return ok ? 700 : -1;
        }
        if (!IS(v, id == N_duration ? R_DUR : R_TIME)) return -1;
        if (!t->narg) return 1;
        if (id == N_time_point && targ_of(v.na->ty, 0) != hashed(t->arg[0])) return -1;
        from = id == N_duration ? v.na->ty : v.na->a.na->ty, to = id == N_duration ? t : targ_of(t, 1);
        if (!to) to = dur_type(prim(T_I64), 1, 1000000000);
        if (hashed(from) == hashed(to)) return 0;
        if (!flt_rep(to)) {
            i64 n1, d1, n2, d2;
            if (flt_rep(from)) return -1;
            period(from, &n1, &d1), period(to, &n2, &d2);
            if (n1 % n2 || d2 % d1) return (i128)n1 * d2 % ((i128)n2 * d1) ? -1 : 500;
        }
        return 500;
    case N_path: return IS(v, R_PATH) ? is_a(v.na->ty, N_path) ? 0 : 300 : is_text(v) ? 500 : -1;
    case N_type_index: return IS(v, R_TYPE) ? 300 : -1;
    case N_type_info: return IS(v, R_TYPE) ? 0 : -1;
    case N_file_time_type: return IS(v, R_TIME) ? 1 : -1;
    case N_format_context:
    case N_format_parse_context: return IS(v, R_CTX) ? 0 : -1;
    case N_mt19937:
    case N_default_random_engine:
    case N_minstd_rand0:
        return IS(v, R_RNG) &&
                (v.na->i == id ||
                    (id != N_mt19937 && v.na->i != N_mt19937 && v.na->i != N_mt19937_64 && v.na->i != N_minstd_rand))
            ? 0
            : -1;
    case N_smatch:
    case N_cmatch: return IS(v, R_MATCH) ? 0 : -1;
    case N_ssub_match: return IS(v, R_SUB) ? 0 : -1;
    }
    return -1;
}
