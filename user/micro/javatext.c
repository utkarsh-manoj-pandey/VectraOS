// SPDX-License-Identifier: GPL-3.0-or-later
// The library of Micro Java, third part: numbers, Math, BigInteger, strings, regular expressions, input, output, files.
#include "javalib.h"
#include "regex.h"
#include <dirent.h>
#include <sys/stat.h>
#include <wctype.h>

// ---- numbers and characters ---------------------------------------------------------------------
void j_dbl_text(struct str *o, double d, bool f)  // Double.toString

{
    char g[40];
    int e;
    if (d != d) str_add(o, "NaN", 3);
    else if (isinf(d)) str_fmt(o, d < 0 ? "-Infinity" : "Infinity");
    else if (d == 0) str_fmt(o, signbit(d) ? "-0.0" : "0.0");
    else {
        if (d < 0) str_ch(o, '-'), d = -d;
        if (d == 4.9406564584124654e-324) {
            str_add(o, "4.9E-324", 8);
            return;
        }
        int n = shortest(d, f, g, &e);
        if (e >= -3 && e < 7) {
            if (e < 0) {
                str_add(o, "0.", 2);
                for (int i = 1; i < -e; i++) str_ch(o, '0');
                str_add(o, g, n);
            } else {
                for (int i = 0; i <= e; i++) str_ch(o, (u32)(i < n ? g[i] : '0'));
                str_ch(o, '.');
                if (n > e + 1) str_add(o, g + e + 1, n - e - 1);
                else str_ch(o, '0');
            }
        } else {
            str_ch(o, (u32)g[0]), str_ch(o, '.');
            if (n > 1) str_add(o, g + 1, n - 1);
            else str_ch(o, '0');
            str_fmt(o, "E%d", e);
        }
    }
}

static int digit_of(u32 c, int radix) {
    int d = c >= '0' && c <= '9' ? (int)c - '0' : c < 128 && isalpha((int)c) ? (int)(c | 32) - 'a' + 10 : -1;
    return d < radix ? d : -1;
}

static bool parse_int(struct str *s, int radix, i64 lo, i64 hi, i64 *r) {
    u32 i = 0;
    bool neg = false;
    if (s->len > 1 && (s->s[0] == '-' || s->s[0] == '+')) neg = s->s[i++] == '-';
    if (i >= s->len) return false;
    __int128 v = 0;
    for (; i < s->len; i++) {
        int d = digit_of((u8)s->s[i], radix);
        if (d < 0) return false;
        v = v * radix + d;
        if (v > (__int128)hi + 1) return false;
    }
    if (neg) v = -v;
    if (v < lo || v > hi) return false;
    *r = (i64)v;
    return true;
}

static val int_of(val s, int radix, bool lng) {
    i64 r;
    if (s.t == T_NIL) throw_new("NumberFormatException", "Cannot parse null string");
    if (radix < 2 || radix > 36)
        throw_new("NumberFormatException",
            radix < 2 ? "radix %d less than Character.MIN_RADIX" : "radix %d greater than Character.MAX_RADIX", radix);
    if (!parse_int(j_str_arg(s), radix, lng ? INT64_MIN : INT32_MIN, lng ? INT64_MAX : INT32_MAX, &r))
        throw_new("NumberFormatException",
            radix != 10 ? "For input string: \"%s\" under radix %d" : "For input string: \"%s\"", s.s->s, radix);
    return lng ? vlong(r) : vint(r);
}

static val dbl_of(val s) {
    if (s.t == T_NIL) throw_new("NullPointerException", "Cannot invoke \"String.length()\" because \"in\" is null");
    const char *p = j_str_arg(s)->s;
    char *e;
    while (isspace((u8)*p)) p++;
    if (!*p) throw_new("NumberFormatException", "empty String");
    double d = strtod(p, &e);
    if (e != p && *e && strchr("dDfF", *e)) e++;
    while (isspace((u8)*e)) e++;
    const char *q = p + (*p == '-' || *p == '+');
    if (e == p || *e || (isalpha((u8)*q) && strncmp(q, "NaN", 3) && strncmp(q, "Infinity", 8)))
        throw_new("NumberFormatException", "For input string: \"%s\"", s.s->s);
    return vdbl(d);
}

static val radix_text(u64 u, int radix, bool neg) {
    char b[70], *p = b + 69;
    *p = 0;
    do *--p = "0123456789abcdefghijklmnopqrstuvwxyz"[u % (u64)radix];
    while (u /= (u64)radix);
    if (neg) *--p = '-';
    return vstr(p);
}

static double cube_root(double x)  // the method of fdlibm, which Java prescribes

{
    if (x == 0 || !isfinite(x)) return x;
    double sign = x < 0 ? -1 : 1, t, r, s, w;
    u64 b;
    x = fabs(x);
    if (x < 0x1.0p-1022) t = 0x1.0p54 * x, memcpy(&b, &t, 8), b = (u64)((u32)(b >> 32) / 3 + 696219795u) << 32 | (u32)b;
    else memcpy(&b, &x, 8), b = (u64)((u32)(b >> 32) / 3 + 715094163u) << 32;
    memcpy(&t, &b, 8);
    r = t * t / x;
    s = 0x1.15f15f15f15f1p-1 + r * t;
    t *= 0x1.6db6db6db6db7p-2 + 0x1.9b6db6db6db6ep0 / (s + 0x1.6a0ea0ea0ea0fp0 + -0x1.691de2532c834p-1 / s);
    memcpy(&b, &t, 8), b = ((b >> 32) + 1) << 32, memcpy(&t, &b, 8);
    s = t * t, r = x / s, w = t + t, r = (r - t) / (w + r), t = t + t * r;
    return sign * t;
}

static val char_static(struct sym *m, val *a, int n) {
    val v = n ? a[0] : NILV;
    u32 c = n ? (u32)to_i(v) : 0;
    bool low = c < 128;
    switch (m->id) {
    case N_isDigit: return vbool(low ? isdigit((int)c) : iswdigit((wint_t)c));
    case N_isLetter:
    case N_isAlphabetic: return vbool(low ? isalpha((int)c) : iswalpha((wint_t)c));
    case N_isLetterOrDigit: return vbool(low ? isalnum((int)c) : iswalnum((wint_t)c));
    case N_isSpaceChar: return vbool(c == ' ' || c == 0xA0 || (!low && iswspace((wint_t)c)));
    case N_isWhitespace: return vbool(low ? isspace((int)c) || (c >= 28 && c < 32) : c != 0xA0 && iswspace((wint_t)c));
    case N_isUpperCase: return vbool(low ? isupper((int)c) : iswupper((wint_t)c));
    case N_isLowerCase: return vbool(low ? islower((int)c) : iswlower((wint_t)c));
    case N_toUpperCase: return mk(v.t, low ? toupper((int)c) : (i64)towupper((wint_t)c));
    case N_toLowerCase: return mk(v.t, low ? tolower((int)c) : (i64)towlower((wint_t)c));
    case N_getNumericValue: return vint(digit_of(c, 36));
    case N_digit: return vint(digit_of(c, ARG(1)));
    case N_forDigit:
        return mk(
            T_CHAR, to_i(v) >= 0 && to_i(v) < to_i(a[1]) ? "0123456789abcdefghijklmnopqrstuvwxyz"[to_i(v) % 36] : 0);
    case N_toString: return self_text(mk(T_CHAR, (i64)c));
    case N_toChars: {
        if (c > 0x10FFFF) throw_new("IllegalArgumentException", "Not a valid Unicode code point: 0x%X", c);
        struct str *s = str_room(4);
        str_ch(s, c);
        val r = java_array(prim(T_CHAR), str_units(s));
        for (u32 i = 0; i < r.a->n; i++) aset(r.a, i, mk(T_CHAR, str_unit(s, (int)i)));
        return r;
    }
    case N_charCount: return vint(c >= 0x10000 ? 2 : 1);
    case N_isSurrogate: return vbool(c >= 0xD800 && c < 0xE000);
    case N_getName: return vstrf("U+%04X", c);
    }
    return NOVAL;
}

val j_num_static(int tag, struct sym *m, val *a, int n)  // Integer, Long, Double, Character, Boolean …

{
    val v = n ? a[0] : NILV, r;
    bool lng = tag == T_I64, whole = tag != T_BOOL && tag != T_CHAR;
    int w = lng ? 64 : 32;
    if (tag == T_CHAR && (r = char_static(m, a, n)).t != T_TAGS) return r;
    if (!n) return NOVAL;
    u64 u = lng ? v.u : (u32)v.i;  // the bits without a sign
    switch (m->id) {
    case N_parseInt:
    case N_parseLong: return v.t != T_STR && v.t != T_NIL ? NOVAL : int_of(v, n > 1 ? ARG(1) : 10, lng);
    case N_parseShort:
    case N_parseByte:
        r = int_of(v, n > 1 ? ARG(1) : 10, false);
        if (cast_num(r, tag).i != r.i)
            throw_new("NumberFormatException", "Value out of range. Value:\"%s\" Radix:10", v.s->s);
        return cast_num(r, tag);
    case N_parseDouble:
    case N_parseFloat: return cast_num(dbl_of(v), tag);
    case N_parseBoolean: return vbool(v.t == T_STR && !strcasecmp(v.s->s, "true"));
    case N_decode: {
        struct str *s = j_str_arg(v);
        char *e;
        long long x = strtoll(s->s, &e, 0);
        if (*e || !s->len) throw_new("NumberFormatException", "For input string: \"%s\"", s->s);
        return box(lng ? vlong(x) : vint(x));
    }
    case N_valueOf:
        if (v.t == T_STR)
            v = tag == T_BOOL  ? vbool(!strcasecmp(v.s->s, "true"))
                : tag >= T_F32 ? cast_num(dbl_of(v), tag)
                               : cast_num(int_of(v, n > 1 ? ARG(1) : 10, lng), tag);
        else if (v.t == T_NIL && tag == T_BOOL) v = vbool(false);
        else if (v.t == T_NIL)
            throw_new(tag >= T_F32 ? "NullPointerException" : "NumberFormatException",
                tag >= T_F32 ? NULL : "Cannot parse null string");
        else if (whole) v = cast_num(v, tag);
        return box(v);
    case N_toString:
        if (n > 1) return radix_text(to_i(v) < 0 ? -(u64)to_i(v) : (u64)to_i(v), ARG(1), to_i(v) < 0);
        return self_text(whole ? cast_num(v, tag) : v);
    case N_compare: return vint(whole ? cmp_val(cast_num(a[0], tag), cast_num(a[1], tag)) : (int)(a[0].i - a[1].i));
    case N_max: return compare(E_GE, a[0], a[1]).i ? cast_num(a[0], tag) : cast_num(a[1], tag);
    case N_min: return compare(E_LE, a[0], a[1]).i ? cast_num(a[0], tag) : cast_num(a[1], tag);
    case N_sum: return arith(E_ADD, cast_num(a[0], tag), cast_num(a[1], tag));
    case N_hashCode: return vint((i32)(u32)java_hash(whole ? cast_num(v, tag) : v));
    case N_signum: return vint((v.i > 0) - (v.i < 0));
    case N_toBinaryString: return radix_text(u, 2, false);
    case N_toHexString: return tag >= T_F32 ? vstrf("%a", v.d) : radix_text(u, 16, false);
    case N_toOctalString: return radix_text(u, 8, false);
    case N_toUnsignedString: return radix_text(u, 10, false);
    case N_bitCount: return vint(__builtin_popcountll(u));
    case N_reverse: {
        u64 x = 0;
        for (int i = 0; i < w; i++) x |= (u >> i & 1) << (w - 1 - i);
        return lng ? vlong((i64)x) : vint((i32)(u32)x);
    }
    case N_reverseBytes: return lng ? vlong((i64)__builtin_bswap64(u)) : vint((i32)__builtin_bswap32((u32)u));
    case N_numberOfLeadingZeros: return vint(u ? __builtin_clzll(u) - (64 - w) : w);
    case N_numberOfTrailingZeros: return vint(u ? __builtin_ctzll(u) : w);
    case N_highestOneBit:
        return mk(
            tag, u ? lng ? (i64)(1ull << (63 - __builtin_clzll(u))) : (i32)(1u << (31 - __builtin_clz((u32)u))) : 0);
    case N_lowestOneBit: return mk(tag, v.i & (i64)-v.u);
    case N_rotateLeft:
    case N_rotateRight: {
        int s = ARG(1) & (w - 1);
        if (m->id == N_rotateRight) s = (w - s) & (w - 1);
        if (!s) return v;
        return lng ? vlong((i64)(u << s | u >> (64 - s))) : vint((i32)((u32)u << s | (u32)u >> (32 - s)));
    }
    case N_toUnsignedLong: return vlong(tag == T_I8 ? (u8)v.i : tag == T_I16 ? (u16)v.i : (u32)v.i);
    case N_toUnsignedInt: return vint(tag == T_I16 ? (u16)v.i : (u8)v.i);
    case N_parseUnsignedInt:
    case N_parseUnsignedLong: {
        struct str *t = j_str_arg(v);
        char *e;
        errno = 0;
        unsigned long long x = strtoull(t->s, &e, n > 1 ? ARG(1) : 10);
        if (*e || !t->len || t->s[0] == '-' || errno)
            throw_new("NumberFormatException", "For input string: \"%s\"", t->s);
        if (!lng && x > 0xffffffffull)
            throw_new("NumberFormatException", "String value %s exceeds range of unsigned int.", t->s);
        return lng ? vlong((i64)x) : vint((i32)(u32)x);
    }
    case N_divideUnsigned:
    case N_remainderUnsigned:
        if (lng ? !a[1].u : !(u32)a[1].i) throw_new("ArithmeticException", "/ by zero");
        if (m->id == N_divideUnsigned)
            return lng ? vlong((i64)(a[0].u / a[1].u)) : vint((i32)((u32)a[0].i / (u32)a[1].i));
        return lng ? vlong((i64)(a[0].u % a[1].u)) : vint((i32)((u32)a[0].i % (u32)a[1].i));
    case N_compareUnsigned:
        return vint(
            lng ? (a[0].u > a[1].u) - (a[0].u < a[1].u) : ((u32)a[0].i > (u32)a[1].i) - ((u32)a[0].i < (u32)a[1].i));
    case N_isNaN: return vbool(v.d != v.d);
    case N_isInfinite: return vbool(isinf(v.d) != 0);
    case N_isFinite: return vbool(isfinite(to_d(v)) != 0);
    case N_doubleToLongBits:
    case N_doubleToRawLongBits: v = vdbl(to_d(v)); return vlong(v.d != v.d ? 0x7ff8000000000000ll : v.i);
    case N_longBitsToDouble: return (val){ .t = T_F64, .i = v.i };
    case N_floatToIntBits:
    case N_floatToRawIntBits: return vint((i32)(u32)java_hash(cast_num(v, T_F32)));
    case N_intBitsToFloat: {
        u32 x = (u32)v.i;
        float f;
        memcpy(&f, &x, 4);
        return (val){ .t = T_F32, .d = f };
    }
    case N_logicalXor: return vbool(a[0].i != a[1].i);
    case N_logicalAnd: return vbool(a[0].i && a[1].i);
    case N_logicalOr: return vbool(a[0].i || a[1].i);
    }
    return NOVAL;
}

static val exact(int op, val a, val b) {
    bool lng = a.t == T_I64 || b.t == T_I64;
    i64 r;
    bool o = op == E_ADD ? __builtin_add_overflow(a.i, b.i, &r)
        : op == E_SUB    ? __builtin_sub_overflow(a.i, b.i, &r)
                         : __builtin_mul_overflow(a.i, b.i, &r);
    if (o || (!lng && r != (i32)r)) throw_new("ArithmeticException", lng ? "long overflow" : "integer overflow");
    return lng ? vlong(r) : vint(r);
}

static val math(struct sym *m, val *a, int n) {
    double x = n ? to_d(a[0]) : 0, y = n > 1 ? to_d(a[1]) : 0;
    bool lng = (n && a[0].t == T_I64) || (n > 1 && a[1].t == T_I64);
    switch (m->id) {
    case N_abs: return IS_FLT(a[0]) ? (val){ .t = a[0].t, .d = fabs(x) } : unary(a[0].i < 0 ? E_NEG : E_POS, a[0]);
    case N_max:
    case N_min:
        if (IS_FLT(a[0]) || IS_FLT(a[1])) {
            double r = m->id == N_max             ? x > y || (x == y && !signbit(x)) ? x : y
                : x < y || (x == y && signbit(x)) ? x
                                                  : y;
            if (x != x || y != y) r = NAN;
            return (val){ .t = a[0].t == T_F64 || a[1].t == T_F64 ? T_F64 : T_F32, .d = r };
        } else {
            i64 r = m->id == N_max ? MAX(a[0].i, a[1].i) : MIN(a[0].i, a[1].i);
            return lng ? vlong(r) : vint(r);
        }
    case N_sqrt: return vdbl(sqrt(x));
    case N_cbrt: return vdbl(cube_root(x));
    case N_pow: return vdbl(pow(x, y));
    case N_floor: return vdbl(floor(x));
    case N_ceil: return vdbl(ceil(x));
    case N_rint: return vdbl(rint(x));
    case N_round:
        if (a[0].t == T_F32) return cast_num(vdbl(floor(x + 0.5)), T_I32);
        return cast_num(vdbl(x == 0.49999999999999994 ? 0 : fabs(x) < 4503599627370496.0 ? floor(x + 0.5) : x), T_I64);
    case N_sin: return vdbl(sin(x));
    case N_cos: return vdbl(cos(x));
    case N_tan: return vdbl(tan(x));
    case N_asin: return vdbl(asin(x));
    case N_acos: return vdbl(acos(x));
    case N_atan: return vdbl(atan(x));
    case N_atan2: return vdbl(atan2(x, y));
    case N_sinh: return vdbl(sinh(x));
    case N_cosh: return vdbl(cosh(x));
    case N_tanh: return vdbl(tanh(x));
    case N_exp: return vdbl(exp(x));
    case N_expm1: return vdbl(expm1(x));
    case N_log: return vdbl(log(x));
    case N_log10: return vdbl(log10(x));
    case N_log1p: return vdbl(log1p(x));
    case N_hypot: return vdbl(hypot(x, y));
    case N_signum: return (val){ .t = a[0].t == T_F32 ? T_F32 : T_F64, .d = x > 0 ? 1 : x < 0 ? -1 : x };
    case N_copySign: return vdbl(copysign(x, y));
    case N_toRadians: return vdbl(x * 0.017453292519943295);
    case N_toDegrees: return vdbl(x * 57.29577951308232);
    case N_fma: return vdbl(fma(x, y, to_d(a[2])));
    case N_ulp: return vdbl(nextafter(fabs(x), INFINITY) - fabs(x));
    case N_random: return vdbl((double)(j_random() >> 11) * 0x1p-53);
    case N_floorMod:
    case N_floorDiv: {
        i64 p = a[0].i, q = a[1].i;
        if (!q) throw_new("ArithmeticException", "/ by zero");
        i64 d = q == -1 ? (i64) - (u64)p : p / q, r = q == -1 ? 0 : p % q;
        if (r && (r < 0) != (q < 0)) d--, r += q;
        if (m->id == N_floorDiv) return lng ? vlong(d) : vint(d);
        return a[1].t == T_I64 ? vlong(r) : vint(r);
    }
    case N_ceilDiv: {
        if (!a[1].i) throw_new("ArithmeticException", "/ by zero");
        i64 d = a[0].i / a[1].i + (a[0].i % a[1].i && (a[0].i < 0) == (a[1].i < 0));
        return lng ? vlong(d) : vint(d);
    }
    case N_addExact: return exact(E_ADD, a[0], a[1]);
    case N_subtractExact: return exact(E_SUB, a[0], a[1]);
    case N_multiplyExact: return exact(E_MUL, a[0], a[1]);
    case N_incrementExact: return exact(E_ADD, a[0], mk(a[0].t, 1));
    case N_decrementExact: return exact(E_SUB, a[0], mk(a[0].t, 1));
    case N_negateExact: return exact(E_SUB, mk(a[0].t, 0), a[0]);
    case N_absExact: return a[0].i < 0 ? exact(E_SUB, mk(a[0].t, 0), a[0]) : a[0];
    case N_toIntExact:
        if (a[0].i != (i32)a[0].i) throw_new("ArithmeticException", "integer overflow");
        return vint(a[0].i);
    case N_clamp:
        if (IS_FLT(a[0]) || IS_FLT(a[1])) return vdbl(fmin(fmax(x, y), to_d(a[2])));
        return mk(a[1].t, MIN(MAX(a[0].i, a[1].i), a[2].i));
    }
    return NOVAL;
}

// ---- whole numbers of any size: digits of 32 bits in b->a, i: how many, j: negative -------------
static struct nat *big_new(i64 n) {
    struct nat *b = nat_new(J_BIG);
    b->a = vS(str_room((int)n * 4 + 8)), b->i = n;
    memset(b->a.s->s, 0, (size_t)n * 4 + 8);
    return b;
}

#define DIG(b) ((u32 *)(((u64)(b)->a.s->s + 3) & ~3ull))

static val big_done(struct nat *b) {
    while (b->i && !DIG(b)[b->i - 1]) b->i--;
    if (!b->i) b->j = 0;
    return vobj(T_NAT, b);
}

val j_big_int(i64 v) {
    struct nat *b = big_new(2);
    u64 u = v < 0 ? -(u64)v : (u64)v;
    DIG(b)[0] = (u32)u, DIG(b)[1] = (u32)(u >> 32), b->j = v < 0;
    return big_done(b);
}

static int mag_cmp(struct nat *a, struct nat *b) {
    if (a->i != b->i) return a->i < b->i ? -1 : 1;
    for (i64 i = a->i - 1; i >= 0; i--)
        if (DIG(a)[i] != DIG(b)[i]) return DIG(a)[i] < DIG(b)[i] ? -1 : 1;
    return 0;
}

int j_big_cmp(struct nat *a, struct nat *b) {
    return a->j != b->j ? a->j ? -1 : 1 : a->j ? -mag_cmp(a, b) : mag_cmp(a, b);
}

static val big_add(struct nat *a, struct nat *b, bool sub) {
    bool nb = (b->j != 0) ^ sub;
    if ((a->j != 0) == nb) {
        struct nat *r = big_new(MAX(a->i, b->i) + 1);
        u64 c = 0;
        for (i64 i = 0; i < r->i; i++)
            c += (i < a->i ? DIG(a)[i] : 0ull) + (i < b->i ? DIG(b)[i] : 0ull), DIG(r)[i] = (u32)c, c >>= 32;
        r->j = a->j;
        return big_done(r);
    }
    bool swap = mag_cmp(a, b) < 0;
    struct nat *x = swap ? b : a, *y = swap ? a : b, *r = big_new(x->i);
    i64 c = 0;
    for (i64 i = 0; i < r->i; i++) c += (i64)DIG(x)[i] - (i < y->i ? (i64)DIG(y)[i] : 0), DIG(r)[i] = (u32)c, c >>= 32;
    r->j = swap ? nb : a->j;
    return big_done(r);
}

static val big_mul(struct nat *a, struct nat *b) {
    struct nat *r = big_new(a->i + b->i);
    for (i64 i = 0; i < a->i; i++) {
        u64 c = 0;
        for (i64 j = 0; j < b->i; j++)
            c += (u64)DIG(a)[i] * DIG(b)[j] + DIG(r)[i + j], DIG(r)[i + j] = (u32)c, c >>= 32;
        if (b->i) DIG(r)[i + b->i] = (u32)c;
    }
    r->j = a->j != b->j;
    return big_done(r);
}

static val big_div(struct nat *a, struct nat *b, val *rem)  // Knuth, algorithm D

{
    if (!b->i) throw_new("ArithmeticException", "BigInteger divide by zero");
    struct nat *q = big_new(a->i + 1), *r = big_new(MAX(a->i, b->i) + 1);
    if (mag_cmp(a, b) < 0) memcpy(DIG(r), DIG(a), (size_t)a->i * 4);
    else if (b->i == 1) {
        u64 c = 0;
        for (i64 i = a->i - 1; i >= 0; i--) c = c << 32 | DIG(a)[i], DIG(q)[i] = (u32)(c / DIG(b)[0]), c %= DIG(b)[0];
        DIG(r)[0] = (u32)c;
    } else {
        int s = __builtin_clz(DIG(b)[b->i - 1]);
        i64 n = b->i, m = a->i - n;
        u32 *u = calloc((size_t)a->i + 2, 4), *v = calloc((size_t)n + 1, 4);
        if (!u || !v) out_of_memory();
        for (i64 i = 0; i < n; i++) v[i] = DIG(b)[i] << s | (i && s ? DIG(b)[i - 1] >> (32 - s) : 0);
        for (i64 i = 0; i <= a->i; i++)
            u[i] = (i < a->i ? DIG(a)[i] << s : 0) | (i && s ? DIG(a)[i - 1] >> (32 - s) : 0);
        for (i64 j = m; j >= 0; j--) {
            u64 num = (u64)u[j + n] << 32 | u[j + n - 1], p = num / v[n - 1], x = num % v[n - 1];
            while (p >> 32 || p * v[n - 2] > (x << 32 | u[j + n - 2])) {
                p--, x += v[n - 1];
                if (x >> 32) break;
            }
            u64 c = 0;
            i64 bor = 0, t;
            for (i64 i = 0; i < n; i++) {
                c += p * v[i];
                t = (i64)u[i + j] - (i64)(u32)c + bor;
                u[i + j] = (u32)t, bor = t >> 32, c >>= 32;
            }
            t = (i64)u[j + n] - (i64)c + bor;
            u[j + n] = (u32)t;
            if (t < 0) {  // one too many
                p--;
                u64 k = 0;
                for (i64 i = 0; i < n; i++) k += (u64)u[i + j] + v[i], u[i + j] = (u32)k, k >>= 32;
                u[j + n] += (u32)k;
            }
            DIG(q)[j] = (u32)p;
        }
        for (i64 i = 0; i < n; i++) DIG(r)[i] = u[i] >> s | (s ? (u32)((u64)u[i + 1] << (32 - s)) : 0);
        free(u), free(v);
    }
    q->j = a->j != b->j, r->j = a->j;
    if (rem) *rem = big_done(r);
    return big_done(q);
}

static val big_parse(struct str *s, int radix) {
    val r = j_big_int(0), rad = j_big_int(radix);
    u32 i = s->len && (s->s[0] == '-' || s->s[0] == '+');
    if (i >= s->len) throw_new("NumberFormatException", "Zero length BigInteger");
    for (u32 k = i; k < s->len; k++) {
        int d = digit_of((u8)s->s[k], radix);
        if (d < 0) throw_new("NumberFormatException", "For input string: \"%s\"", s->s);
        r = big_add(big_mul(r.na, rad.na).na, j_big_int(d).na, false);
    }
    if (s->s[0] == '-' && r.na->i) r.na->j = 1;
    return r;
}

void j_big_text(struct str *o, struct nat *a, int radix) {
    if (!a->i) {
        str_ch(o, '0');
        return;
    }
    u32 *d = malloc((size_t)a->i * 4), base = (u32)radix;
    int k = 1, len = (int)a->i, at = 0;
    while ((u64)base * (u64)radix <= 0xFFFFFFFFu) base *= (u32)radix, k++;  // k digits at a time
    char *b = malloc((size_t)a->i * 33 + 40);
    if (!d || !b) out_of_memory();
    memcpy(d, DIG(a), (size_t)a->i * 4);
    while (len) {
        u64 c = 0;
        for (int i = len - 1; i >= 0; i--) c = c << 32 | d[i], d[i] = (u32)(c / base), c %= base;
        while (len && !d[len - 1]) len--;
        for (int i = 0; i < k && (len || c); i++)
            b[at++] = "0123456789abcdefghijklmnopqrstuvwxyz"[c % (u32)radix], c /= (u32)radix;
    }
    if (a->j) str_ch(o, '-');
    while (at) str_ch(o, (u32)b[--at]);
    free(d), free(b);
}

static i64 big_long(struct nat *a) {
    u64 u = (a->i > 0 ? DIG(a)[0] : 0) | (a->i > 1 ? (u64)DIG(a)[1] << 32 : 0);
    return (i64)(a->j ? -u : u);
}

static val big_pow(struct nat *b, i64 e) {
    val x = vobj(T_NAT, b), r = j_big_int(1);
    if (e < 0) throw_new("ArithmeticException", "Negative exponent");
    for (; e; e >>= 1) {
        if (e & 1) r = big_mul(r.na, x.na);
        if (e > 1) x = big_mul(x.na, x.na);
    }
    return r;
}

static val big_modpow(val b, val e, val mod) {
    val x, r = j_big_int(1), two = j_big_int(2), q;
    if (!mod.na->i || mod.na->j) throw_new("ArithmeticException", "BigInteger: modulus not positive");
    big_div(b.na, mod.na, &x);
    if (x.na->j) x = big_add(x.na, mod.na, false);
    for (; e.na->i; e = q) {
        val bit;
        q = big_div(e.na, two.na, &bit);
        if (bit.na->i) big_div(big_mul(r.na, x.na).na, mod.na, &r);
        big_div(big_mul(x.na, x.na).na, mod.na, &x);
    }
    big_div(r.na, mod.na, &r);
    return r;
}

static bool big_prime(struct nat *b)  // Miller-Rabin

{
    static const u8 bases[] = { 2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37 };
    val self = vobj(T_NAT, b), one = j_big_int(1), two = j_big_int(2), r;
    if (b->j || j_big_cmp(b, two.na) < 0) return false;
    for (int i = 0; i < LEN(bases); i++) {
        val p = j_big_int(bases[i]);
        if (j_big_cmp(b, p.na) == 0) return true;
        big_div(b, p.na, &r);
        if (!r.na->i) return false;
    }
    val less = big_add(b, one.na, true), d = less;
    int s = 0;
    for (val q = big_div(d.na, two.na, &r); !r.na->i; q = big_div(d.na, two.na, &r)) d = q, s++;
    for (int i = 0; i < LEN(bases); i++) {
        val x = big_modpow(j_big_int(bases[i]), d, self);
        bool ok = j_big_cmp(x.na, one.na) == 0 || j_big_cmp(x.na, less.na) == 0;
        for (int k = 1; k < s && !ok; k++) big_div(big_mul(x.na, x.na).na, b, &x), ok = j_big_cmp(x.na, less.na) == 0;
        if (!ok) return false;
    }
    return true;
}

u32 j_big_hash(struct nat *b) {
    u32 h = 0;
    for (i64 i = b->i; i-- > 0;) h = h * 31 + DIG(b)[i];
    return b->j ? -h : h;
}

static val big_bits(struct nat *a, struct nat *b, int op)  // on two's complement numbers

{
    i64 n = MAX(a->i, b->i) + 1;
    struct nat *r = big_new((int)n);
    u64 ca = a->j, cb = b->j, cr;
    u32 sign = op == '&' ? a->j & b->j : op == '|' ? a->j | b->j : a->j ^ b->j;
    cr = sign;
    for (i64 i = 0; i < n; i++) {
        u64 x = i < a->i ? DIG(a)[i] : 0, y = i < b->i ? DIG(b)[i] : 0;
        if (a->j) x = (u32)~x + ca, ca = x >> 32, x = (u32)x;
        if (b->j) y = (u32)~y + cb, cb = y >> 32, y = (u32)y;
        u64 z = op == '&' ? x & y : op == '|' ? x | y : x ^ y;
        if (sign) z = (u32)~z + cr, cr = z >> 32;
        DIG(r)[i] = (u32)z;
    }
    r->i = n, r->j = sign;
    return big_done(r);
}

static val big_method(struct nat *b, struct sym *m, val *a, int n) {
    struct nat *c = n && a[0].t == T_NAT ? a[0].na : NULL;
    val r, self = vobj(T_NAT, b), zero = j_big_int(0);
    if (n && a[0].t == T_NIL && m->id != N_equals) throw_new("NullPointerException", NULL);
    switch (m->id) {
    case N_add: return big_add(b, c, false);
    case N_subtract: return big_add(b, c, true);
    case N_multiply: return big_mul(b, c);
    case N_divide: return big_div(b, c, NULL);
    case N_remainder: big_div(b, c, &r); return r;
    case N_mod:
        if (c->j || !c->i) throw_new("ArithmeticException", "BigInteger: modulus not positive");
        big_div(b, c, &r);
        return r.na->j ? big_add(r.na, c, false) : r;
    case N_divideAndRemainder: {
        val x = java_array(j_type("BigInteger"), 2);
        aset(x.a, 0, big_div(b, c, &r)), aset(x.a, 1, r);
        return x;
    }
    case N_pow: return big_pow(b, to_i(a[0]));
    case N_modPow: return big_modpow(self, a[0], a[1]);
    case N_modInverse: {  // extended Euclid
        val x = a[0], y, s = j_big_int(0), t = j_big_int(1), q;
        big_div(b, c, &y);
        if (y.na->j) y = big_add(y.na, c, false);
        while (y.na->i) {
            q = big_div(x.na, y.na, &r), x = y, y = r;
            r = big_add(s.na, big_mul(q.na, t.na).na, true), s = t, t = r;
        }
        if (j_big_cmp(x.na, j_big_int(1).na)) throw_new("ArithmeticException", "BigInteger not invertible.");
        return s.na->j ? big_add(s.na, c, false) : s;
    }
    case N_gcd: {
        val x = self, y = a[0];
        while (y.na->i) big_div(x.na, y.na, &r), x = y, y = r;
        return x.na->j ? big_add(zero.na, x.na, true) : x;
    }
    case N_negate: return big_add(zero.na, b, true);
    case N_abs: return b->j ? big_add(zero.na, b, true) : self;
    case N_signum: return vint(b->i ? b->j ? -1 : 1 : 0);
    case N_max: return j_big_cmp(b, c) >= 0 ? self : a[0];
    case N_min: return j_big_cmp(b, c) <= 0 ? self : a[0];
    case N_compareTo: return vint(j_big_cmp(b, c));
    case N_sqrt: {
        val x = self, two = j_big_int(2);
        if (b->j) throw_new("ArithmeticException", "Negative BigInteger");
        while (b->i) {
            val y = big_div(big_add(x.na, big_div(b, x.na, NULL).na, false).na, two.na, NULL);
            if (j_big_cmp(y.na, x.na) >= 0) break;
            x = y;
        }
        return x;
    }
    case N_shiftLeft: return big_mul(b, big_pow(j_big_int(2).na, to_i(a[0])).na);
    case N_shiftRight:
        r = big_div(b, big_pow(j_big_int(2).na, to_i(a[0])).na, &zero);
        return zero.na->j ? big_add(r.na, j_big_int(1).na, true) : r;
    case N_and: return big_bits(b, c, '&');
    case N_or: return big_bits(b, c, '|');
    case N_xor: return big_bits(b, c, '^');
    case N_andNot: return big_bits(b, big_add(j_big_int(-1).na, c, true).na, '&');
    case N_not: return big_add(j_big_int(-1).na, b, true);
    case N_setBit: return big_bits(b, big_pow(j_big_int(2).na, to_i(a[0])).na, '|');
    case N_clearBit:
        return big_bits(b, big_add(j_big_int(-1).na, big_pow(j_big_int(2).na, to_i(a[0])).na, true).na, '&');
    case N_flipBit: return big_bits(b, big_pow(j_big_int(2).na, to_i(a[0])).na, '^');
    case N_getLowestSetBit:
        for (i64 i = 0; i < b->i; i++)
            if (DIG(b)[i]) return vint(i * 32 + __builtin_ctz(DIG(b)[i]));
        return vint(-1);
    case N_floatValue: return cast_num(big_method(b, intern("doubleValue", 11), a, 0), T_F32);
    case N_bitLength: return vint(b->i ? b->i * 32 - __builtin_clz(DIG(b)[b->i - 1]) : 0);
    case N_bitCount: {
        int k = 0;
        for (i64 i = 0; i < b->i; i++) k += __builtin_popcount(DIG(b)[i]);
        return vint(k);
    }
    case N_testBit: return vbool(ARG(0) / 32 < b->i && DIG(b)[ARG(0) / 32] >> (ARG(0) & 31) & 1);
    case N_intValue: return vint((i32)big_long(b));
    case N_longValue: return vlong(big_long(b));
    case N_longValueExact:
    case N_intValueExact: {
        bool lng = m->id == N_longValueExact;
        i64 v = big_long(b);
        if (b->i > 2 || (b->i && (v < 0) != (b->j != 0)) || (!lng && v != (i32)v))
            throw_new("ArithmeticException", "BigInteger out of %s range", lng ? "long" : "int");
        return lng ? vlong(v) : vint(v);
    }
    case N_doubleValue: {
        struct str *s = str_room(40);
        j_big_text(s, b, 10);
        return vdbl(strtod(s->s, NULL));
    }
    case N_isProbablePrime: return vbool(big_prime(b));
    case N_nextProbablePrime:
        for (r = big_add(b, j_big_int(1).na, false); !big_prime(r.na);) r = big_add(r.na, j_big_int(1).na, false);
        return r;
    case N_toString: {
        struct str *s = str_room(40);
        j_big_text(s, b, n ? ARG(0) : 10);
        return vS(s);
    }
    }
    return NOVAL;
}

// ---- regular expressions ------------------------------------------------------------------------
static struct rx *regex(struct str *s, int flags) {
    static struct {
        struct sym *s;
        int flags;
        struct rx *r;
    } cache[64];
    struct sym *y = intern(s->s, (int)s->len);
    int h = (y->id * 9 + flags) & 63;
    if (cache[h].s != y || cache[h].flags != flags)
        cache[h].r = rx_new(y->s, y->len, flags), cache[h].s = y, cache[h].flags = flags;
    int at;
    const char *err = rx_error(cache[h].r, &at);
    if (err)
        throw_new("java.util.regex.PatternSyntaxException",
            at < y->len ? "%s near index %d\n%s\n%*s^" : "%s near index %d\n%s", err, at, y->s, at, "");
    return cache[h].r;
}

static int after(struct str *s, const int *cap)  // where the search goes on after a match

{
    int i = cap[1];
    if (cap[1] > cap[0]) return i;
    for (i++; i < (int)s->len && (s->s[i] & 0xC0) == 0x80; i++) {}
    return i;
}

static val str_array(struct arr *l) {
    val r = java_array(j_type("String"), (int)l->n);
    for (u32 i = 0; i < l->n; i++) aset(r.a, i, aget(l, i));
    return r;
}

static val split(struct str *s, struct rx *rx, i64 limit) {
    struct arr *l = arr_new(A_LIST, 0, 0);
    int cap[RX_GROUPS * 2], at = 0, from = 0;
    while ((limit <= 0 || l->n < limit - 1) && from <= (int)s->len && rx_find(rx, s->s, (int)s->len, from, cap)) {
        from = after(s, cap);
        if (!cap[0] && !cap[1]) continue;  // an empty match at the start counts for nothing
        apush(l, vstrn(s->s + at, cap[0] - at)), at = cap[1];
    }
    apush(l, l->n ? vstrn(s->s + at, (int)s->len - at) : vS(s));
    if (limit == 0 && l->n > 1)
        while (l->n && !aget(l, l->n - 1).s->len) l->n--;
    return str_array(l);
}

static void replacement(struct str *o, struct str *r, struct str *s, int *cap, struct rx *rx)  // $1, ${name} and \$

{
    for (u32 i = 0; i < r->len; i++) {
        char c = r->s[i];
        if (c == '\\' && i + 1 < r->len) str_add(o, &r->s[++i], 1);
        else if (c == '$') {
            int g = -1;
            const char *e;
            if (i + 1 >= r->len)
                throw_new("IllegalArgumentException", "Illegal group reference: group index is missing");
            if (isdigit((u8)r->s[i + 1])) g = r->s[++i] - '0';
            else if (r->s[i + 1] == '{' && (e = memchr(r->s + i, '}', r->len - i)) != NULL)
                g = rx_named(rx, intern(r->s + i + 2, (int)(e - r->s - i - 2))), i = (u32)(e - r->s);
            else throw_new("IllegalArgumentException", "Illegal group reference");
            if (g < 0 || g > rx_groups(rx)) throw_new("IndexOutOfBoundsException", "No group %d", g);
            if (cap[g * 2] >= 0) str_add(o, s->s + cap[g * 2], cap[g * 2 + 1] - cap[g * 2]);
        } else str_add(o, &c, 1);
    }
}

static val matcher(val text, struct rx *rx, const int *cap) {
    struct nat *t = nat_new(J_MATCHER);  // a: text, b: offsets of the groups, i: where to go on
    t->a = text, t->p = rx;
    if (cap) {
        struct arr *g = arr_new(A_LIST, T_I32, 0);
        for (int i = 0; i <= rx_groups(rx) * 2 + 1; i++) apush(g, vint(cap[i]));
        t->b = vA(g);
    }
    return vobj(T_NAT, t);
}

static val replace_rx(struct str *s, struct rx *rx, val with, bool all) {
    struct str *o = str_room((int)s->len + 16);
    int cap[RX_GROUPS * 2], at = 0, from = 0;
    while (from <= (int)s->len && rx_find(rx, s->s, (int)s->len, from, cap)) {
        str_add(o, s->s + at, cap[0] - at);
        if (with.t == T_STR) replacement(o, with.s, s, cap, rx);
        else replacement(o, text_of(call1(with, matcher(vS(s), rx, cap))), s, cap, rx);
        at = cap[1], from = after(s, cap);
        if (!all) break;
    }
    if (at < (int)s->len) str_add(o, s->s + at, (int)s->len - at);
    return vS(o);
}

static i64 unit_at(struct str *s, i64 byte)  // number of the UTF-16 unit at a byte offset

{
    if (byte < 0 || str_ascii(s)) return byte;
    i64 n = 0;
    for (i64 i = 0; i < byte; i++) n += ((s->s[i] & 0xC0) != 0x80) + ((s->s[i] & 0xF8) == 0xF0);
    return n;
}

static i64 byte_at(struct str *s, i64 unit) { return str_ascii(s) ? unit : (i64)str_sub(s, 0, (int)unit)->len; }

static val matcher_method(struct nat *t, struct sym *m, val *a, int n) {
    struct rx *rx = t->p;
    struct str *s = t->a.s;
    int cap[RX_GROUPS * 2], g = 0;
    bool ok;
    switch (m->id) {
    case N_find:
    case N_matches:
    case N_lookingAt:
        if (n) t->i = byte_at(s, to_i(a[0]));
        ok = m->id == N_find ? t->i <= s->len && rx_find(rx, s->s, (int)s->len, (int)t->i, cap)
                             : rx_at(rx, s->s, (int)s->len, 0, m->id == N_matches, cap);
        t->b = ok ? matcher(t->a, rx, cap).na->b : NILV;
        if (ok) t->i = after(s, cap);
        return vbool(ok);
    case N_group:
    case N_start:
    case N_end: {
        if (t->b.t != T_ARR) throw_new("IllegalStateException", "No match found");
        if (n && a[0].t == T_STR) {
            g = rx_named(rx, intern(a[0].s->s, (int)a[0].s->len));
            if (g < 0) throw_new("IllegalArgumentException", "No group with name <%s>", a[0].s->s);
        } else if (n) g = ARG(0);
        if (g < 0 || g > rx_groups(rx)) throw_new("IndexOutOfBoundsException", "No group %d", g);
        i64 f = aget(t->b.a, (u32)g * 2).i, e = aget(t->b.a, (u32)g * 2 + 1).i;
        if (m->id == N_start) return vint(unit_at(s, f));
        if (m->id == N_end) return vint(unit_at(s, e));
        return f < 0 ? NILV : vstrn(s->s + f, (int)(e - f));
    }
    case N_groupCount: return vint(rx_groups(rx));
    case N_replaceAll:
    case N_replaceFirst: return replace_rx(s, rx, a[0], m->id == N_replaceAll);
    case N_reset:
        t->i = 0, t->b = NILV;
        if (n) t->a = vS(j_str_arg(a[0]));
        return vobj(T_NAT, t);
    case N_hitEnd: return vbool(t->i >= s->len);
    case N_toMatchResult: return vobj(T_NAT, t);
    case N_results: {
        val l = list_new();
        for (int from = (int)t->i; from <= (int)s->len && rx_find(rx, s->s, (int)s->len, from, cap);
            from = after(s, cap))
            apush(l.a, matcher(t->a, rx, cap));
        return j_stream(iter_new(I_ARR, l, NILV), S_OBJ);
    }
    }
    return NOVAL;
}

// ---- strings ------------------------------------------------------------------------------------
struct str *j_str_arg(val v) {
    if (v.t == T_NIL) throw_new("NullPointerException", NULL);
    if (v.t == T_NAT && v.na->type == J_PATTERN) return v.na->a.s;
    return text_of(v);
}

static i64 find(struct str *s, struct str *t, i64 from)  // byte offsets

{
    if (from < 0) from = 0;
    if (from > s->len) return -1;
    const char *p = memmem(s->s + from, (size_t)(s->len - from), t->s, t->len);
    return p ? p - s->s : -1;
}

static i64 rfind(struct str *s, struct str *t, i64 from) {
    for (i64 i = MIN(from, (i64)s->len - (i64)t->len); i >= 0; i--)
        if (!memcmp(s->s + i, t->s, t->len)) return i;
    return -1;
}

val j_case(struct str *s, bool up) {
    struct str *r = str_room((int)s->len);
    if (str_ascii(s)) {
        str_add(r, s->s, (int)s->len);
        for (u32 i = 0; i < r->len; i++) r->s[i] = (char)(up ? toupper(r->s[i]) : tolower(r->s[i]));
        return vS(r);
    }
    for (const char *p = s->s, *e = p + s->len; p < e;) {
        u32 c = utf8_get(&p, e);
        if (c == 0xDF && up) str_add(r, "SS", 2);
        else str_ch(r, (u32)(up ? towupper((wint_t)c) : towlower((wint_t)c)));
    }
    return vS(r);
}

static val strip(struct str *s, bool l, bool r) {
    u32 a = 0, b = s->len;
    while (l && a < b && (u8)s->s[a] <= ' ') a++;
    while (r && b > a && (u8)s->s[b - 1] <= ' ') b--;
    return a == 0 && b == s->len ? vS(s) : vstrn(s->s + a, (int)(b - a));
}

static val chars_of(struct str *s, bool points) {
    struct arr *l = arr_new(A_LIST, T_I32, 0);
    if (points || str_ascii(s))
        for (const char *p = s->s, *e = p + s->len; p < e;) apush(l, vint(utf8_get(&p, e)));
    else
        for (int i = 0, n = str_units(s); i < n; i++) apush(l, vint(str_unit(s, i)));
    return j_stream(iter_new(I_ARR, vA(l), NILV), S_INT);
}

static val lines_of(struct str *s) {
    val l = list_new();
    for (const char *p = s->s, *e = p + s->len; p < e;) {
        const char *q = memchr(p, '\n', (size_t)(e - p));
        if (!q) q = e;
        apush(l.a, vstrn(p, (int)(q - p - (q > p && q[-1] == '\r'))));
        p = q + 1;
    }
    return l;
}

static val substring(struct str *s, i64 f, i64 t, i64 len) {
    if (f < 0 || t > len || f > t)
        throw_new("StringIndexOutOfBoundsException", "Range [%lld, %lld) out of bounds for length %lld", (long long)f,
            (long long)t, (long long)len);
    return vS(str_sub(s, (int)f, (int)t));
}

static val format(val *a, int n) {
    struct str *o = str_room(60);
    int k = n > 1 && a[0].t == T_NAT ? 1 : 0;  // a Locale in front
    struct str *f = j_str_arg(a[k]);
    // the arguments as an array
    if (n == k + 2 && a[k + 1].t == T_ARR && a[k + 1].a->h.flag == A_ARRAY && !a[k + 1].a->h.ek) {
        struct arr *l = a[k + 1].a;
        fmt_c(o, f->s, l->n ? (val *)adata(l) : NULL, (int)l->n);
    } else fmt_c(o, f->s, a + k + 1, n - k - 1);
    return vS(o);
}

static val builder_method(struct str *s, struct sym *m, val *a, int n) {
    val self = vS(s), x = n ? a[0] : NILV;
    switch (m->id) {
    case N_append:
        if (x.t == T_ARR && x.a->h.ek == T_CHAR) {
            i64 from = n > 1 ? to_i(a[1]) : 0, cnt = n > 2 ? to_i(a[2]) : x.a->n;
            for (i64 i = 0; i < cnt; i++) str_ch(s, (u32)aget(x.a, (u32)(from + i)).i);
        } else if (n == 3) {
            struct str *t = j_str_arg(x);
            val u = substring(t, to_i(a[1]), to_i(a[2]), str_units(t));
            str_add(s, u.s->s, (int)u.s->len);
        } else if (x.t >= T_STR && x.t != T_STR) {
            struct str *t = text_of(x);
            str_add(s, t->s, (int)t->len);
        } else to_text(s, x);
        return self;
    case N_appendCodePoint: str_ch(s, (u32)to_i(x)); return self;
    case N_reverse: {
        struct str *r = str_room((int)s->len);
        for (i64 i = (i64)s->len, j; i > 0; i = j) {
            for (j = i - 1; j > 0 && (s->s[j] & 0xC0) == 0x80; j--) {}
            str_add(r, s->s + j, (int)(i - j));
        }
        memcpy(s->s, r->s, s->len), s->hash = 0;
        return self;
    }
    case N_setLength: {
        i64 len = str_units(s), want = to_i(x);
        if (want < len) {
            s->len = (u32)byte_at(s, want), s->s[s->len] = 0, s->ascii = 2, s->hash = 0;
            return NILV;
        }
        while (len++ < want) str_ch(s, 0);
        return NILV;
    }
    case N_insert:
    case N_deleteCharAt:
    case N_delete:
    case N_replace:
    case N_setCharAt: {
        i64 len = str_units(s), f = to_i(x), t = f;
        struct str *mid = str_room(8);
        if (m->id == N_deleteCharAt || m->id == N_setCharAt) {
            if (f < 0 || f >= len)
                throw_new("StringIndexOutOfBoundsException", "Index %lld out of bounds for length %lld", (long long)f,
                    (long long)len);
            t = f + 1;
        }
        if (m->id == N_setCharAt) {
            if (str_ascii(s) && to_i(a[1]) < 128) return s->s[f] = (char)to_i(a[1]), s->hash = 0, NILV;
            str_ch(mid, (u32)to_i(a[1]));
        } else if (m->id == N_insert) {
            if (f < 0 || f > len)
                throw_new("StringIndexOutOfBoundsException", "Range [%lld, %lld) out of bounds for length %lld",
                    (long long)f, (long long)len, (long long)len);
            to_text(mid, a[1]);
        } else if (m->id == N_delete || m->id == N_replace) {
            t = MIN(to_i(a[1]), len);
            if (f < 0 || f > t)
                throw_new("StringIndexOutOfBoundsException", "Range [%lld, %lld) out of bounds for length %lld",
                    (long long)f, (long long)t, (long long)len);
            if (m->id == N_replace) to_text(mid, a[2]);
        }
        f = byte_at(s, f), t = byte_at(s, t);
        struct str *rest = str_new(s->s + t, (int)(s->len - t));
        s->len = (u32)f, s->s[f] = 0, s->ascii = 2, s->hash = 0;
        str_add(s, mid->s, (int)mid->len), str_add(s, rest->s, (int)rest->len);
        return m->id == N_setCharAt ? NILV : self;
    }
    case N_capacity: return vint(MAX((i64)s->cap - 1, 16));
    case N_ensureCapacity:
    case N_trimToSize: return NILV;
    }
    return NOVAL;
}

val j_str_method(val self, struct sym *m, val *a, int n) {
    struct str *s = self.s;
    i64 len;
    val x = n ? a[0] : NILV;
    switch (m->id) {
    case N_length: return vint(str_units(s));
    case N_charAt:
    case N_codePointAt:
        len = str_units(s);
        if (to_i(x) < 0 || to_i(x) >= len)
            throw_new("StringIndexOutOfBoundsException", "Index %lld out of bounds for length %lld", (long long)to_i(x),
                (long long)len);
        if (m->id == N_codePointAt && !str_ascii(s)) {
            const char *p = s->s + byte_at(s, to_i(x));
            return vint(utf8_get(&p, s->s + s->len));
        }
        return mk(m->id == N_charAt ? T_CHAR : T_I32, str_unit(s, (int)to_i(x)));
    case N_isEmpty: return vbool(!s->len);
    case N_substring:
    case N_subSequence: len = str_units(s); return substring(s, to_i(x), n > 1 ? to_i(a[1]) : len, len);
    case N_indexOf: {
        struct str *t = x.t == T_STR ? x.s : text_of(mk(T_CHAR, to_i(x)));
        i64 end = n > 2 ? byte_at(s, MIN(to_i(a[2]), str_units(s))) : (i64)s->len,
            r = find(s, t, n > 1 ? byte_at(s, MIN(MAX(to_i(a[1]), 0), str_units(s))) : 0);
        return vint(r + t->len > end ? -1 : unit_at(s, r));
    }
    case N_lastIndexOf:
        return vint(unit_at(s,
            rfind(s, x.t == T_STR ? x.s : text_of(mk(T_CHAR, to_i(x))),
                n > 1 ? to_i(a[1]) < 0 ? -1 : byte_at(s, MIN(to_i(a[1]), str_units(s))) : (i64)s->len)));
    case N_compareTo:
        if (x.t == T_NIL)
            throw_new("NullPointerException", "Cannot read field \"value\" because \"anotherString\" is null");
        return vint(cmp_val(vS(text_of(self)), vS(text_of(x))));
    case N_chars: return chars_of(s, false);
    case N_codePoints: return chars_of(s, true);
    case N_equals: return vbool(eq_val(self, x));
    case N_hashCode: return vint((i32)(u32)java_hash(self));
    case N_toString: return self.o->flag ? vstrn(s->s, (int)s->len) : self;
    case N_repeat:
        if (self.o->flag) {  // StringBuilder.repeat(what, count)
            struct str *t = x.t == T_STR ? x.s : text_of(mk(T_CHAR, to_i(x)));
            for (i64 k = to_i(a[1]); k > 0; k--) str_add(s, t->s, (int)t->len);
            return self;
        }
    }
    if (self.o->flag) return builder_method(s, m, a, n);
    switch (m->id) {
    case N_isBlank: return vbool(!strip(s, true, true).s->len);
    case N_contains: return vbool(find(s, j_str_arg(x), 0) >= 0);
    case N_startsWith: {
        struct str *t = j_str_arg(x);
        i64 o = n > 1 ? to_i(a[1]) : 0;
        if (o < 0 || o > str_units(s)) return vbool(false);
        o = byte_at(s, o);
        return vbool(o + t->len <= s->len && !memcmp(s->s + o, t->s, t->len));
    }
    case N_endsWith: {
        struct str *t = j_str_arg(x);
        return vbool(t->len <= s->len && !memcmp(s->s + s->len - t->len, t->s, t->len));
    }
    case N_equalsIgnoreCase: return vbool(x.t == T_STR && eq_val(j_case(s, false), j_case(x.s, false)));
    case N_compareToIgnoreCase: return vint(cmp_val(j_case(s, false), j_case(j_str_arg(x), false)));
    case N_toUpperCase: return j_case(s, true);
    case N_toLowerCase: return j_case(s, false);
    case N_trim:
    case N_strip: return strip(s, true, true);
    case N_stripLeading: return strip(s, true, false);
    case N_stripTrailing: return strip(s, false, true);
    case N_concat:
        if (x.t == T_NIL)
            throw_new("NullPointerException", "Cannot invoke \"String.isEmpty()\" because \"str\" is null");
        return arith(E_ADD, self, vS(j_str_arg(x)));
    case N_repeat: {
        i64 k = to_i(x);
        if (k < 0) throw_new("IllegalArgumentException", "count is negative: %lld", (long long)k);
        if (k * (i64)s->len > INT32_MAX - 64)
            throw_new("OutOfMemoryError", "Required length exceeds implementation limit");
        struct str *r = str_room((int)(s->len * (u64)k));
        while (k-- > 0) str_add(r, s->s, (int)s->len);
        return vS(r);
    }
    case N_replace: {
        struct str *f = j_str_arg(x), *t = j_str_arg(a[1]), *r = str_room((int)s->len);
        i64 at = 0, p;
        if (!f->len) {  // between all characters
            for (u32 i = 0; i <= s->len; i++) {
                if (i == s->len || (s->s[i] & 0xC0) != 0x80) str_add(r, t->s, (int)t->len);
                if (i < s->len) str_add(r, s->s + i, 1);
            }
            return vS(r);
        }
        while ((p = find(s, f, at)) >= 0)
            str_add(r, s->s + at, (int)(p - at)), str_add(r, t->s, (int)t->len), at = p + f->len;
        str_add(r, s->s + at, (int)(s->len - at));
        return vS(r);
    }
    case N_replaceAll:
    case N_replaceFirst: return replace_rx(s, regex(j_str_arg(x), 0), vS(j_str_arg(a[1])), m->id == N_replaceAll);
    case N_matches: {
        int cap[RX_GROUPS * 2];
        return vbool(rx_at(regex(j_str_arg(x), 0), s->s, (int)s->len, 0, true, cap));
    }
    case N_split: {
        struct str *p = j_str_arg(x);
        return split(
            s, regex(p, p->len == 1 && !strchr(".$|()[{^?*+\\", p->s[0]) ? RX_LITERAL : 0), n > 1 ? to_i(a[1]) : 0);
    }
    case N_toCharArray: {
        int k = str_units(s);
        val r = java_array(prim(T_CHAR), k);
        for (int i = 0; i < k; i++) aset(r.a, (u32)i, mk(T_CHAR, str_unit(s, i)));
        return r;
    }
    case N_getBytes: {
        val r = java_array(prim(T_I8), (int)s->len);
        for (u32 i = 0; i < s->len; i++) aset(r.a, i, mk(T_I8, (i8)s->s[i]));
        return r;
    }
    case N_lines: return j_stream(iter_new(I_ARR, lines_of(s), NILV), S_OBJ);
    case N_formatted: {
        struct str *o = str_room(60);
        fmt_c(o, s->s, a, n);
        return vS(o);
    }
    case N_intern: return java_literal(s);
    case N_contentEquals: return vbool(eq_val(self, vS(j_str_arg(x))));
    case N_codePointCount: {
        i64 c = 0;
        struct str *t = str_sub(s, ARG(0), ARG(1));
        for (const char *p = t->s, *e = p + t->len; p < e; c++) utf8_get(&p, e);
        return vint(c);
    }
    case N_indent: {
        struct arr *l = lines_of(s).a;
        struct str *r = str_room((int)s->len + 40);
        for (u32 i = 0; i < l->n; i++) {
            struct str *t = aget(l, i).s;
            i64 k = to_i(x), cut = 0;
            for (i64 j = 0; j < k; j++) str_ch(r, ' ');
            while (cut < -k && cut < t->len && isspace((u8)t->s[cut])) cut++;
            str_add(r, t->s + cut, (int)(t->len - cut)), str_ch(r, '\n');
        }
        return vS(r);
    }
    case N_regionMatches: {
        int k = n == 5;
        struct str *t = j_str_arg(a[k + 1]);
        i64 o = to_i(a[k]), q = to_i(a[k + 2]), c = to_i(a[k + 3]);
        if (o < 0 || q < 0 || o + c > str_units(s) || q + c > str_units(t)) return vbool(false);
        val y = vS(str_sub(s, (int)o, (int)(o + c))), z = vS(str_sub(t, (int)q, (int)(q + c)));
        return vbool(k && truthy(a[0]) ? eq_val(j_case(y.s, false), j_case(z.s, false)) : eq_val(y, z));
    }
    case N_stripIndent:
    case N_translateEscapes: return self;
    }
    return NOVAL;
}

// ---- input, output, files -----------------------------------------------------------------------
static struct str *read_file(struct str *name) {
    struct stat st;
    if (stat(name->s, &st) == 0 && S_ISDIR(st.st_mode)) return errno = EISDIR, NULL;
    FILE *f = fopen(name->s, "rb");
    if (!f) return NULL;
    struct str *s = str_room(4000);
    char b[8192];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) str_add(s, b, (int)k);
    fclose(f);
    return s;
}

static void write_file(struct str *name, struct str *s, bool append) {
    FILE *f = fopen(name->s, append ? "ab" : "wb");
    if (!f) throw_new("java.io.FileNotFoundException", "%s (%s)", name->s, strerror(errno));
    fwrite(s->s, 1, s->len, f);
    fclose(f);
}

static bool fill(struct nat *r)  // a: text, i: position, j: nothing more comes

{
    if (r->j) return false;
    struct str *s = r->a.s;
    if (r->i > 4096 && r->i == s->len) s->len = 0, r->i = 0;
    struct str *l = str_room(80);
    if (!read_line(l)) return r->j = 1, false;
    str_add(s, l->s, (int)l->len), str_ch(s, '\n');
    return true;
}

static val reader(val src, int type) {
    if (src.t == T_NAT && (src.na->type == J_READER || src.na->type == J_SCANNER)) return src.na->type = type, src;
    struct nat *r = nat_new(type);
    if (src.t == T_NAT && src.na->type == J_PATH) {
        struct str *s = read_file(src.na->a.s);
        if (!s) throw_new("java.io.FileNotFoundException", "%s (%s)", src.na->a.s->s, strerror(errno));
        src = vS(s);
    }
    if (src.t == T_STR) r->a = src, r->j = 1;
    else {  // the keyboard: one for all
        struct nat *in = j_nat(J_IN).na;
        if (!in->a.t) in->a = vobj(T_NAT, nat_new(type)), in->a.na->a = vS(str_room(200));
        in->a.na->type = type;
        return in->a;
    }
    return vobj(T_NAT, r);
}

static bool token(struct nat *r, i64 *from, i64 *to) {
    for (;;) {
        struct str *s = r->a.s;
        i64 i = r->i, e;
        while (i < s->len && isspace((u8)s->s[i])) i++;
        for (e = i; e < s->len && !isspace((u8)s->s[e]);) e++;
        if (e == i) r->i = MAX(r->i, 0);
        if (e > i && (e < s->len || !fill(r))) return *from = i, *to = e, true;
        if (e == i && !fill(r)) return false;
    }
}

static val read_ln(struct nat *r) {
    while (!memchr(r->a.s->s + r->i, '\n', r->a.s->len - (size_t)r->i))
        if (!fill(r)) break;
    if (r->i >= r->a.s->len) return NILV;
    const char *p = r->a.s->s + r->i, *q = memchr(p, '\n', r->a.s->len - (size_t)r->i);
    int len = (int)(q ? q - p : r->a.s->len - r->i);
    r->i += len + (q != NULL);
    return vstrn(p, len && p[len - 1] == '\r' ? len - 1 : len);
}

static bool looks_like(const char *s, bool dbl)  // a number?

{
    if (*s == '-' || *s == '+') s++;
    if (dbl) {
        char *e;
        strtod(s, &e);
        return isdigit((u8)s[*s == '.']) && !*e;
    }
    while (isdigit((u8)*s)) s++;
    return !*s && isdigit((u8)s[-1]);
}

static val reader_method(struct nat *r, struct sym *m, val *a, int n)  // Scanner and BufferedReader

{
    i64 f, t, v;
    int radix = n && IS_INT(a[0]) ? ARG(0) : 10;
    bool lng = m->id == N_nextLong || m->id == N_hasNextLong;
    struct str *s;
    val x;
    switch (m->id) {
    case N_nextLine:
        x = read_ln(r);
        if (x.t == T_NIL) throw_new("java.util.NoSuchElementException", "No line found");
        return x;
    case N_readLine: return read_ln(r);
    case N_hasNextLine:
    case N_ready: return vbool(r->i < r->a.s->len || fill(r));
    case N_hasNext: return vbool(token(r, &f, &t));
    case N_hasNextInt:
    case N_hasNextLong:
        return vbool(token(r, &f, &t) &&
            parse_int(str_new(r->a.s->s + f, (int)(t - f)), radix, lng ? INT64_MIN : INT32_MIN,
                lng ? INT64_MAX : INT32_MAX, &v));
    case N_hasNextDouble: return vbool(token(r, &f, &t) && looks_like(str_new(r->a.s->s + f, (int)(t - f))->s, true));
    case N_hasNextBoolean:
        if (!token(r, &f, &t)) return vbool(false);
        s = str_new(r->a.s->s + f, (int)(t - f));
        return vbool(!strcasecmp(s->s, "true") || !strcasecmp(s->s, "false"));
    case N_next:
    case N_nextInt:
    case N_nextLong:
    case N_nextDouble:
    case N_nextFloat:
    case N_nextBoolean:
        if (!token(r, &f, &t)) throw_new("java.util.NoSuchElementException", NULL);
        s = str_new(r->a.s->s + f, (int)(t - f));
        x = vS(s);
        if (m->id == N_nextInt || lng) {
            if (!parse_int(s, radix, lng ? INT64_MIN : INT32_MIN, lng ? INT64_MAX : INT32_MAX, &v))
                throw_new("java.util.InputMismatchException",
                    looks_like(s->s, false) ? "For input string: \"%s\"" : NULL, s->s);
            x = lng ? vlong(v) : vint(v);
        } else if (m->id == N_nextDouble || m->id == N_nextFloat) {
            if (!looks_like(s->s, true)) throw_new("java.util.InputMismatchException", NULL);
            x = cast_num(vdbl(strtod(s->s, NULL)), m->id == N_nextFloat ? T_F32 : T_F64);
        } else if (m->id == N_nextBoolean) {
            if (strcasecmp(s->s, "true") && strcasecmp(s->s, "false"))
                throw_new("java.util.InputMismatchException", NULL);
            x = vbool(!strcasecmp(s->s, "true"));
        }
        r->i = t;
        return x;
    case N_read: {
        if (r->i >= r->a.s->len && !fill(r)) return vint(-1);
        const char *z = r->a.s->s + r->i, *z0 = z;
        u32 c = utf8_get(&z, r->a.s->s + r->a.s->len);
        r->i += z - z0;
        return vint(c);
    }
    case N_lines:
    case N_readAllLines: {
        val l = list_new();
        while ((x = read_ln(r)).t != T_NIL) apush(l.a, x);
        return m->id == N_lines ? j_stream(iter_new(I_ARR, l, NILV), S_OBJ) : l;
    }
    case N_close:
    case N_mark:
    case N_reset:
    case N_useLocale: return NILV;
    }
    return NOVAL;
}

static val print_method(struct nat *w, struct sym *m, val *a, int n)  // System.out, PrintWriter, FileWriter

{
    static struct str **line;
    if (!line) line = mem(sizeof *line), *line = str_room(4000);
    struct str *o = w->type == J_WRITER ? w->b.s : *line, *t = NULL;
    // a toString() may print something itself
    if (n && (a[0].t > T_STR || m->id == N_printf || m->id == N_format))
        t = m->id == N_printf || m->id == N_format      ? format(a, n).s
            : a[0].t == T_ARR && a[0].a->h.ek == T_CHAR ? NULL
                                                        : text_of(a[0]);
    if (o == *line) o->len = 0, o->ascii = 1;
    switch (m->id) {
    case N_println:
    case N_print:
    case N_write:
    case N_append:
    case N_printf:
    case N_format:
        if (t) str_add(o, t->s, (int)t->len);
        else if (n && a[0].t == T_ARR)
            for (u32 i = 0; i < a[0].a->n; i++) str_ch(o, (u32)aget(a[0].a, i).i);
        else if (n && m->id == N_write && IS_INT(a[0])) str_ch(o, (u32)a[0].i);
        else if (n) to_text(o, a[0]);
        if (m->id == N_println) str_ch(o, '\n');
        break;
    case N_newLine: str_ch(o, '\n'); break;
    case N_flush:
    case N_close:
        if (w->type == J_OUT) out_flush();
        if (w->type == J_WRITER && w->a.t == T_STR) write_file(w->a.s, w->b.s, w->i), w->b.s->len = 0, w->i = 1;
        return NILV;
    case N_getBuffer: return w->b;
    case N_checkError: return vbool(false);
    default: return NOVAL;
    }
    if (w->type == J_OUT) out(o->s, (int)o->len);
    else if (w->type == J_ERR) err_out(o->s, (int)o->len);
    return m->id == N_append || m->id == N_printf || m->id == N_format ? vobj(T_NAT, w) : NILV;
}

static val path(val s) {
    if (s.t == T_NAT) return s;
    struct nat *p = nat_new(J_PATH);
    p->a = vS(j_str_arg(s));
    return vobj(T_NAT, p);
}

static val listing(struct str *dir, bool names) {
    val l = list_new();
    DIR *d = opendir(dir->s);
    if (!d) return NILV;
    for (struct dirent *e; (e = readdir(d)) != NULL;)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            apush(l.a, names ? vstr(e->d_name) : path(vstrf("%s/%s", dir->s, e->d_name)));
    closedir(d);
    return l;
}

static bool make_dirs(struct str *p) {
    bool made = false;
    for (u32 i = 1; i <= p->len; i++)
        if (i == p->len || p->s[i] == '/') made = mkdir(str_new(p->s, (int)i)->s, 0777) == 0;
    return made;
}

static struct str *normal(struct str *p)  // without "." and ".."

{
    struct str *o = str_room((int)p->len + 2);
    bool root = p->s[0] == '/';
    for (const char *s = p->s; *s;) {
        while (*s == '/') s++;
        const char *e = strchrnul(s, '/');
        int n = (int)(e - s);
        if (n == 2 && !memcmp(s, "..", 2) && o->len && !(o->len >= 2 && !memcmp(o->s + o->len - 2, "..", 2))) {
            const char *b = memrchr(o->s, '/', o->len);
            o->len = b ? (u32)(b - o->s) : 0, o->s[o->len] = 0;
        } else if (n && !(n == 1 && *s == '.')) {
            if (o->len || root) str_ch(o, '/');
            str_add(o, s, n);
        }
        s = e;
    }
    if (!o->len && root) str_ch(o, '/');
    return o;
}

static void walk(struct str *p, struct arr *l, int depth) {
    apush(l, path(vS(p)));
    struct stat st;
    if (depth <= 0 || stat(p->s, &st) || !S_ISDIR(st.st_mode)) return;
    val v = listing(p, false);
    if (v.t)
        for (u32 i = 0; i < v.a->n; i++) walk(aget(v.a, i).na->a.s, l, depth - 1);
}

static val path_method(struct nat *p, struct sym *m, val *a) {
    struct str *s = p->a.s;
    struct stat st;
    const char *base = strrchr(s->s, '/');
    switch (m->id) {
    case N_exists: return vbool(stat(s->s, &st) == 0);
    case N_notExists: return vbool(stat(s->s, &st) != 0);
    case N_isFile:
    case N_isRegularFile: return vbool(stat(s->s, &st) == 0 && S_ISREG(st.st_mode));
    case N_isDirectory: return vbool(stat(s->s, &st) == 0 && S_ISDIR(st.st_mode));
    case N_canRead: return vbool(access(s->s, R_OK) == 0);
    case N_canWrite: return vbool(access(s->s, W_OK) == 0);
    case N_length: return vlong(stat(s->s, &st) == 0 ? st.st_size : 0);
    case N_getName: return vstr(base ? base + 1 : s->s);
    case N_getFileName: return path(vstr(base ? base + 1 : s->s));
    case N_getParentFile:
    case N_getParent: return base ? path(vstrn(s->s, MAX((int)(base - s->s), 1))) : NILV;
    case N_getRoot: return s->s[0] == '/' ? path(vstr("/")) : NILV;
    case N_getNameCount: {
        int k = 0;
        for (const char *q = s->s; *q; q++) k += *q != '/' && (q == s->s || q[-1] == '/');
        return vint(k);
    }
    case N_isAbsolute: return vbool(s->s[0] == '/');
    case N_isHidden: return vbool((base ? base[1] : s->s[0]) == '.');
    case N_canExecute: return vbool(access(s->s, X_OK) == 0);
    case N_lastModified:
        return vlong(stat(s->s, &st) == 0 ? st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000 : 0);
    case N_normalize: return path(vS(normal(s)));
    case N_startsWith: {
        struct str *q = j_str_arg(a[0].t == T_NAT ? a[0].na->a : a[0]);
        return vbool(s->len >= q->len && !memcmp(s->s, q->s, q->len) &&
            (s->len == q->len || s->s[q->len] == '/' || (q->len && q->s[q->len - 1] == '/')));
    }
    case N_endsWith: {
        struct str *q = j_str_arg(a[0].t == T_NAT ? a[0].na->a : a[0]);
        return vbool(s->len >= q->len && !memcmp(s->s + s->len - q->len, q->s, q->len) &&
            (s->len == q->len || s->s[s->len - q->len - 1] == '/'));
    }
    case N_relativize: {
        struct str *q = path(a[0]).na->a.s, *o = str_room(40);
        u32 same = 0;
        for (u32 i = 0;; i++) {
            bool x = i >= s->len || s->s[i] == '/', y = i >= q->len || q->s[i] == '/';
            if (x && y) same = i;
            if (i >= s->len || i >= q->len || s->s[i] != q->s[i]) break;
        }
        for (u32 i = same; i < s->len; i++)
            if (s->s[i] == '/' || (!same && !i)) str_add(o, o->len ? "/.." : "..", o->len ? 3 : 2);
        if (same < q->len) {
            if (o->len) str_ch(o, '/');
            str_add(o, q->s + same + (q->s[same] == '/'), (int)(q->len - same) - (q->s[same] == '/'));
        }
        return path(vS(o));
    }
    case N_renameTo: return vbool(rename(s->s, path(a[0]).na->a.s->s) == 0);
    case N_deleteOnExit: return NILV;
    case N_getPath:
    case N_toString: return p->a;
    case N_getAbsolutePath:
    case N_getCanonicalPath:
    case N_getAbsoluteFile:
    case N_toRealPath:
    case N_toAbsolutePath: {
        char b[4096];
        val r = s->s[0] == '/' || !getcwd(b, sizeof b) ? p->a : vstrf("%s/%s", b, s->s);
        if (m->id == N_getCanonicalPath || m->id == N_toRealPath) r = vS(normal(r.s));
        return m->id == N_getAbsolutePath || m->id == N_getCanonicalPath ? r : path(r);
    }
    case N_resolveSibling:
    case N_resolve: {
        struct str *q = path(a[0]).na->a.s;
        if (m->id == N_resolveSibling) return path(base ? vstrf("%.*s/%s", (int)(base - s->s), s->s, q->s) : vS(q));
        return path(q->s[0] == '/' || !s->len ? vS(q)
                : !q->len                     ? vS(s)
                                              : vstrf("%s%s%s", s->s, s->s[s->len - 1] == '/' ? "" : "/", q->s));
    }
    case N_toFile:
    case N_toPath: return vobj(T_NAT, p);
    case N_delete: return vbool(remove(s->s) == 0);
    case N_mkdir: return vbool(mkdir(s->s, 0777) == 0);
    case N_mkdirs: return vbool(make_dirs(s));
    case N_createNewFile:
        if (access(s->s, F_OK) == 0) return vbool(false);
        write_file(s, str_new("", 0), true);
        return vbool(true);
    case N_list:
    case N_listFiles: {
        val l = listing(s, m->id == N_list);
        return l.t ? str_array(l.a) : l;
    }
    }
    return NOVAL;
}

static val temp_name(val dir, val pre, const char *post, bool isdir) {
    val v = vstrf(
        "%s/%sXXXXXX%s", dir.t == T_NIL ? "/tmp" : path(dir).na->a.s->s, pre.t == T_NIL ? "" : text_of(pre)->s, post);
    if (isdir ? !mkdtemp(v.s->s) : (close(mkstemps(v.s->s, (int)strlen(post))), access(v.s->s, F_OK) != 0))
        throw_new("java.io.IOException", "%s: %s", v.s->s, strerror(errno));
    return path(v);
}

static val files_static(struct sym *m, val *a, int n) {
    if (m->id == N_createTempDirectory)
        return n > 1 && a[1].t == T_STR ? temp_name(a[0], a[1], "", true) : temp_name(NILV, a[0], "", true);
    if (m->id == N_createTempFile)
        return n > 2 && (a[2].t == T_STR || a[2].t == T_NIL) && a[0].t == T_NAT
            ? temp_name(a[0], a[1], a[2].t == T_NIL ? ".tmp" : a[2].s->s, false)
            : temp_name(NILV, a[0], a[1].t == T_NIL ? ".tmp" : a[1].s->s, false);
    struct str *p = path(a[0]).na->a.s, *s;
    switch (m->id) {
    case N_newBufferedWriter: return j_text_new(N_FileWriter, a, 1);
    case N_createFile:
        if (access(p->s, F_OK) == 0) throw_new("java.nio.file.FileAlreadyExistsException", "%s", p->s);
        write_file(p, str_new("", 0), false);
        return a[0];
    case N_copy:
    case N_move: {
        struct str *q = path(a[1]).na->a.s;
        bool over = false;
        for (int i = 2; i < n; i++) over |= !strcmp(text_of(a[i])->s, "REPLACE_EXISTING");
        if (access(p->s, F_OK)) throw_new("java.nio.file.NoSuchFileException", "%s", p->s);
        if (!over && access(q->s, F_OK) == 0) throw_new("java.nio.file.FileAlreadyExistsException", "%s", q->s);
        if (m->id == N_move && rename(p->s, q->s) == 0) return a[1];
        if ((s = read_file(p)) != NULL) write_file(q, s, false);
        else make_dirs(q);
        if (m->id == N_move) remove(p->s);
        return a[1];
    }
    case N_walk: {
        val l = list_new();
        walk(p, l.a, n > 1 && IS_INT(a[1]) ? ARG(1) : 1000);
        return j_stream(iter_new(I_ARR, l, NILV), S_OBJ);
    }
    case N_isSameFile: {
        struct stat x, y;
        return vbool(
            !stat(p->s, &x) && !stat(path(a[1]).na->a.s->s, &y) && x.st_ino == y.st_ino && x.st_dev == y.st_dev);
    }

    case N_readString:
    case N_readAllLines:
    case N_lines:
    case N_newBufferedReader:
    case N_readAllBytes:
        if (!(s = read_file(p))) throw_new("java.nio.file.NoSuchFileException", "%s", p->s);
        if (m->id == N_readString) return vS(s);
        if (m->id == N_newBufferedReader) return reader(vS(s), J_READER);
        if (m->id == N_readAllBytes) return j_str_method(vS(s), intern("getBytes", 8), NULL, 0);
        return m->id == N_lines ? j_stream(iter_new(I_ARR, lines_of(s), NILV), S_OBJ) : lines_of(s);
    case N_writeString:
    case N_write:
        if (a[1].t == T_STR) s = a[1].s;
        else {
            struct arr *l = a[1].t == T_ARR ? a[1].a : j_as_list(a[1]).a;
            s = str_room(200);
            for (u32 i = 0; i < l->n; i++)
                if (l->h.ek == T_I8) str_add(s, (char[]){ (char)aget(l, i).i }, 1);
                else to_text(s, aget(l, i)), str_ch(s, '\n');
        }
        bool more = false;
        for (int i = 2; i < n; i++) more |= !strcmp(text_of(a[i])->s, "APPEND");
        write_file(p, s, more);
        return a[0];
    case N_deleteIfExists: return vbool(remove(p->s) == 0);
    case N_delete:
        if (remove(p->s))
            throw_new(errno == ENOTEMPTY || errno == EEXIST ? "java.nio.file.DirectoryNotEmptyException"
                                                            : "java.nio.file.NoSuchFileException",
                "%s", p->s);
        return NILV;
    case N_size: return path_method(path(a[0]).na, intern("length", 6), a);
    case N_createDirectory:
        if (mkdir(p->s, 0777))
            throw_new(
                errno == EEXIST ? "java.nio.file.FileAlreadyExistsException" : "java.nio.file.NoSuchFileException",
                "%s", p->s);
        return a[0];
    case N_createDirectories: make_dirs(p); return a[0];
    case N_list: {
        val l = listing(p, false);
        if (!l.t) throw_new("java.nio.file.NoSuchFileException", "%s", p->s);
        return j_stream(iter_new(I_ARR, l, NILV), S_OBJ);
    }
    }
    return path_method(path(a[0]).na, m, a + 1);
}

static val runtime_method(struct sym *m) {
    i64 total = (i64)MAX(gc_bytes, gc_limit);
    switch (m->id) {
    case N_availableProcessors: return vint(MAX(sysconf(_SC_NPROCESSORS_ONLN), 1));
    case N_totalMemory: return vlong(total);
    case N_freeMemory: return vlong(total - (i64)gc_bytes);
    case N_maxMemory: return vlong((i64)sysconf(_SC_PHYS_PAGES) * 4096);
    case N_gc: return NILV;
    }
    return NOVAL;
}

val j_nat_method(struct nat *w, struct sym *m, val *a, int n) {
    switch (w->type) {
    case J_OUT:
    case J_ERR:
    case J_WRITER: return print_method(w, m, a, n);
    case J_IN: return m->id == N_read ? vint(read_char()) : NOVAL;
    case J_SCANNER:
    case J_READER: return reader_method(w, m, a, n);
    case J_VIEW: return j_view_method(w, m, a, n);
    case J_BIG: return big_method(w, m, a, n);
    case J_MATCHER: return matcher_method(w, m, a, n);
    case J_PATH: return path_method(w, m, a);
    case J_RUNTIME: return runtime_method(m);
    case J_PATTERN:
        if (m->id == N_matcher) return matcher(vS(j_str_arg(a[0])), w->p, NULL);
        if (m->id == N_split) return split(j_str_arg(a[0]), w->p, n > 1 ? to_i(a[1]) : 0);
        if (m->id == N_splitAsStream) return j_stream(iter_new(I_ARR, split(j_str_arg(a[0]), w->p, 0), NILV), S_OBJ);
        if (m->id == N_pattern) return w->a;
    }
    return NOVAL;
}

// ---- static methods and new …() -----------------------------------------------------------------
static val chars_text(struct arr *c, i64 from, i64 n) {
    struct str *s = str_room((int)n);
    for (i64 i = from; i < from + n; i++) str_ch(s, (u32)aget(c, (u32)i).i);
    return vS(s);
}

val j_text_static(int cls, struct sym *m, val *a, int n) {
    switch (cls) {
    case N_Math:
    case N_StrictMath: return math(m, a, n);
    case N_IO:
        if (m->id == N_println || m->id == N_print) return print_method(j_nat(J_OUT).na, m, a, n);
        if (m->id != N_readln) return NOVAL;
        if (n) print_method(j_nat(J_OUT).na, intern("print", 5), a, n);
        return read_ln(reader(j_nat(J_IN), J_READER).na);
    case N_String:
        switch (m->id) {
        case N_format: return format(a, n);
        case N_valueOf:
        case N_copyValueOf:
            if (a[0].t == T_ARR && a[0].a->h.ek == T_CHAR)
                return chars_text(a[0].a, n > 1 ? to_i(a[1]) : 0, n > 2 ? to_i(a[2]) : a[0].a->n);
            return self_text(a[0]);
        case N_join: {
            struct str *s = str_room(40), *sep = j_str_arg(a[0]);
            val one = n == 2 ? a[1] : NILV, l;
            if (n == 2 && one.t != T_STR && one.t != T_NIL) l = j_as_list(one);
            else {
                l = list_new();
                for (int i = 1; i < n; i++) apush(l.a, a[i]);
            }
            for (u32 i = 0; i < l.a->n; i++) {
                if (i) str_add(s, sep->s, (int)sep->len);
                to_text(s, aget(l.a, i));
            }
            return vS(s);
        }
        }
        return NOVAL;
    case N_BigInteger: return m->id == N_valueOf ? j_big_int(to_i(a[0])) : NOVAL;
    case N_Pattern: {
        if (m->id == N_matches) {
            int cap[RX_GROUPS * 2];
            struct str *s = j_str_arg(a[1]);
            return vbool(rx_at(regex(j_str_arg(a[0]), 0), s->s, (int)s->len, 0, true, cap));
        }
        if (m->id == N_quote) return vstrf("\\Q%s\\E", j_str_arg(a[0])->s);
        if (m->id != N_compile) return NOVAL;
        struct nat *p = nat_new(J_PATTERN);
        i64 f = n > 1 ? to_i(a[1]) : 0;
        p->a = vS(j_str_arg(a[0])),
        p->p = regex(p->a.s, (f & 2 ? RX_ICASE : 0) | (f & 8 ? RX_MULTI : 0) | (f & 32 ? RX_DOTALL : 0));
        return vobj(T_NAT, p);
    }
    case N_Matcher:
        if (m->id == N_quoteReplacement) {
            struct str *s = j_str_arg(a[0]), *r = str_room((int)s->len);
            for (u32 i = 0; i < s->len; i++) {
                if (s->s[i] == '$' || s->s[i] == '\\') str_ch(r, '\\');
                str_add(r, s->s + i, 1);
            }
            return vS(r);
        }
        return NOVAL;
    case N_Path:
    case N_Paths: {
        if (n == 1) return path(a[0]);
        struct str *s = str_new(j_str_arg(a[0])->s, (int)j_str_arg(a[0])->len);
        for (int i = 1; i < n; i++) str_ch(s, '/'), to_text(s, a[i]);
        return path(vS(s));
    }
    case N_Files: return files_static(m, a, n);
    case N_File:  // createTempFile(name, end[, folder])
        if (m->id != N_createTempFile || n < 2) return NOVAL;
        return temp_name(n > 2 ? a[2] : NILV, a[0], a[1].t == T_NIL ? ".tmp" : j_str_arg(a[1])->s, false);
    case N_Locale: return j_nat(J_LOCALE);
    case N_Charset: return vstr("UTF-8");
    }
    return NOVAL;
}

val j_text_new(int cls, val *a, int n) {
    val x = n ? a[0] : NILV, r;
    switch (cls) {
    case N_String:
        if (!n) return vstr("");
        if (x.t == T_ARR && x.a->h.ek == T_I8) {
            struct str *s = str_room((int)x.a->n);
            for (u32 i = 0; i < x.a->n; i++) str_add(s, (char[]){ (char)aget(x.a, i).i }, 1);
            return vS(s);
        }
        if (x.t == T_ARR) return chars_text(x.a, n > 1 ? to_i(a[1]) : 0, n > 2 ? to_i(a[2]) : x.a->n);
        return vstrn(j_str_arg(x)->s, (int)j_str_arg(x)->len);
    case N_StringBuilder:
    case N_StringBuffer:
        r = vS(str_room(16)), r.o->flag = 1;
        if (n && !IS_INT(x)) str_add(r.s, j_str_arg(x)->s, (int)j_str_arg(x)->len);
        return r;
    case N_Scanner: return reader(x, J_SCANNER);
    case N_InputStreamReader:
    case N_BufferedReader:
    case N_StringReader: return reader(x, J_READER);
    case N_FileReader: return reader(path(x), J_READER);
    case N_File: return path(n > 1 ? vstrf("%s/%s", j_str_arg(a[0])->s, j_str_arg(a[1])->s) : x);
    case N_FileWriter:
    case N_PrintWriter:
    case N_BufferedWriter:
    case N_StringWriter: {
        if (x.t == T_NAT && (x.na->type == J_WRITER || x.na->type == J_OUT || x.na->type == J_ERR)) return x;
        struct nat *w = nat_new(J_WRITER);  // a: name of the file, b: text, i: append
        w->b = vS(str_room(200));
        if (n && cls != N_StringWriter) {
            w->a = path(x).na->a, w->i = n > 1 && truthy(a[1]);
            if (!w->i) write_file(w->a.s, w->b.s, false);
        }
        return vobj(T_NAT, w);
    }
    case N_BigInteger: return big_parse(j_str_arg(x), n > 1 ? ARG(1) : 10);
    }
    return NOVAL;
}
