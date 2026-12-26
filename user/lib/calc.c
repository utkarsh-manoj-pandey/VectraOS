// SPDX-License-Identifier: GPL-3.0-or-later
#include "calc.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct st {
    const char *p;
    struct calc *c;
    int depth;
};

static double expr(struct st *s, int prec);

static void ws(struct st *s) {
    for (;;) {
        while (isspace((unsigned char)*s->p) || *s->p == '_') s->p++;
        if (!strncmp(s->p, "\xc2\xa0", 2)) s->p += 2;
        else break;
    }
}

static int eat(struct st *s, const char *t) {
    ws(s);
    size_t n = strlen(t);
    if (strncmp(s->p, t, n)) return 0;
    s->p += n;
    return 1;
}

static double bad(struct st *s, const char *m) {
    if (!s->c->error) s->c->error = m;
    return 0;
}

static double fact(struct st *s, double v) {
    if (v < 0 || v != floor(v)) return tgamma(v + 1);
    if (v > 170) return bad(s, "too large");
    double r = 1;
    for (int i = 2; i <= (int)v; i++) r *= i;
    return r;
}

static double func(struct st *s, const char *n, int l) {
    static const struct {
        const char *n;
        int k;
    } F[] = { { "sin", 1 }, { "cos", 2 }, { "tan", 3 }, { "asin", 4 }, { "acos", 5 }, { "atan", 6 }, { "sinh", 7 },
        { "cosh", 8 }, { "tanh", 9 }, { "ln", 10 }, { "log", 11 }, { "log2", 12 }, { "exp", 13 }, { "sqrt", 14 },
        { "cbrt", 15 }, { "abs", 16 }, { "floor", 17 }, { "ceil", 18 }, { "round", 19 }, { "pow", 20 }, { "min", 21 },
        { "max", 22 }, { "gcd", 23 }, { "lcm", 24 }, { "mod", 25 }, { "atan2", 26 }, { "hypot", 27 }, { "fact", 28 },
        { "sign", 29 }, { "deg", 30 }, { "rad", 31 }, { "ncr", 32 }, { "npr", 33 }, { "asinh", 34 }, { "acosh", 35 },
        { "atanh", 36 } };
    int k = 0;
    for (unsigned i = 0; i < sizeof(F) / sizeof(*F); i++)
        if ((int)strlen(F[i].n) == l && !strncasecmp(F[i].n, n, l)) k = F[i].k;
    if (!k) {
        static const struct {
            const char *n;
            double v;
        } C[] = { { "pi", M_PI }, { "e", M_E }, { "tau", 2 * M_PI }, { "phi", 1.618033988749894848 } };
        for (int i = 0; i < 4; i++)
            if ((int)strlen(C[i].n) == l && !strncasecmp(C[i].n, n, l)) return C[i].v;
        if (l == 3 && !strncasecmp(n, "ans", 3)) return s->c->ans;
        int known = 0;
        if (s->c->var) {
            double v = s->c->var(s->c->arg, n, l, &known);
            if (known) return v;
        }
        return bad(s, "unknown name");
    }
    double a, b = 0, dr = s->c->degrees ? M_PI / 180 : 1;
    int two = 0;
    if (eat(s, "(")) {
        a = expr(s, 0);
        if (eat(s, ",") || eat(s, ";")) {
            b = expr(s, 0);
            two = 1;
            if (k == 21 || k == 22) {
                a = k == 21 ? fmin(a, b) : fmax(a, b);
                while (eat(s, ",") || eat(s, ";")) {
                    b = expr(s, 0);
                    a = k == 21 ? fmin(a, b) : fmax(a, b);
                }
                b = a;
            }
        }
        if (!eat(s, ")")) {
            ws(s);
            if (*s->p) return bad(s, "missing )");
        }
    } else a = expr(s, 6);
    if ((k == 20 || (k >= 23 && k <= 27) || k == 32 || k == 33) && !two) return bad(s, "two numbers needed");
    switch (k) {
    case 1: {
        double x = a * dr, r = sin(x);
        return fabs(r) < 1e-15 ? 0 : r;
    }
    case 2: {
        double r = cos(a * dr);
        return fabs(r) < 1e-15 ? 0 : r;
    }
    case 3: {
        double c = cos(a * dr);
        if (fabs(c) < 1e-15) return bad(s, "undefined");
        double r = tan(a * dr);
        return fabs(r) < 1e-15 ? 0 : r;
    }
    case 4:
    case 5:
        if (a < -1 || a > 1) return bad(s, "undefined");
        return (k == 4 ? asin(a) : acos(a)) / dr;
    case 6: return atan(a) / dr;
    case 7: return sinh(a);
    case 8: return cosh(a);
    case 9: return tanh(a);
    case 10:
    case 11:
    case 12:
        if (a <= 0) return bad(s, "undefined");
        return k == 10 ? log(a) : k == 11 ? log10(a) : log2(a);
    case 13: return exp(a);
    case 14:
        if (a < 0) return bad(s, "undefined");
        return sqrt(a);
    case 15: return cbrt(a);
    case 16: return fabs(a);
    case 17: return floor(a);
    case 18: return ceil(a);
    case 19:
        if (two) {
            double p = pow(10, b);
            return round(a * p) / p;
        }
        return round(a);
    case 20: return pow(a, b);
    case 21:
    case 22: return a;
    case 23:
    case 24: {
        double x = fabs(floor(a)), y = fabs(floor(b)), z = x * y;
        while (y) {
            double t = fmod(x, y);
            x = y;
            y = t;
        }
        return k == 23 ? x : x ? z / x : 0;
    }
    case 25:
        if (!b) return bad(s, "division by zero");
        return a - b * floor(a / b);
    case 26: return atan2(a, b) / dr;
    case 27: return hypot(a, b);
    case 28: return fact(s, a);
    case 29: return a > 0 ? 1 : a < 0 ? -1 : 0;
    case 30: return a * 180 / M_PI;
    case 31: return a * M_PI / 180;
    case 32:
    case 33: {
        if (a < 0 || b < 0 || b > a) return 0;
        double r = 1;
        for (double i = 0; i < b; i++) r = r * (a - i) / (k == 32 ? i + 1 : 1);
        return round(r);
    }
    case 34: return asinh(a);
    case 35: return acosh(a);
    case 36: return atanh(a);
    }
    return 0;
}

static int based(struct st *s, double *v) {  // numbers typed in base 2, 8 or 16; 0x and 0b still work
    int b = s->c->base, n = 0;
    const char *p = s->p;
    if (!b || b == 10 || (*p == '0' && ((p[1] | 32) == 'x' || (b != 16 && (p[1] | 32) == 'b')))) return 0;
    while (isalnum((unsigned char)p[n])) {
        int d = isdigit((unsigned char)p[n]) ? p[n] - '0' : (p[n] | 32) - 'a' + 10;
        if (d >= b) {
            if (!isdigit((unsigned char)*p)) return 0;
            *v = bad(s, "digit not allowed in this base");
            return 1;
        }
        n++;
    }
    if (!n) return 0;
    *v = strtoull(p, NULL, b);
    s->p = p + n;
    return 1;
}

static double prim(struct st *s) {
    ws(s);
    double v;
    if (++s->depth > 200) return bad(s, "too complex");
    if (based(s, &v)) {
    } else if (eat(s, "-") || eat(s, "\xe2\x88\x92")) v = -expr(s, 5);
    else if (eat(s, "+")) v = expr(s, 5);
    else if (eat(s, "(")) {
        v = expr(s, 0);
        if (!eat(s, ")")) {
            ws(s);
            if (*s->p) bad(s, "missing )");
        }
    } else if (eat(s, "\xe2\x88\x9a")) {
        v = expr(s, 6);
        v = v < 0 ? bad(s, "undefined") : sqrt(v);
    } else if (eat(s, "\xcf\x80")) v = M_PI;
    else if (isdigit((unsigned char)*s->p) || *s->p == '.') {
        char *e;
        if (s->p[0] == '0' && (s->p[1] | 32) == 'b') {
            v = strtoull(s->p + 2, &e, 2);
        } else if (s->p[0] == '0' && (s->p[1] | 32) == 'x') v = strtoull(s->p, &e, 16);
        else {
            char t[80];
            int n = 0;
            const char *q = s->p;
            while (n < 79 && (isdigit((unsigned char)*q) || *q == '.' || *q == '_')) {
                if (*q != '_') t[n++] = *q;
                q++;
            }
            if ((*q | 32) == 'e' &&
                (isdigit((unsigned char)q[1]) || ((q[1] == '-' || q[1] == '+') && isdigit((unsigned char)q[2])))) {
                t[n++] = 'e';
                q++;
                if (!isdigit((unsigned char)*q)) t[n++] = *q++;
                while (n < 79 && isdigit((unsigned char)*q)) t[n++] = *q++;
            }
            t[n] = 0;
            char *te;
            v = strtod(t, &te);
            if (*te || te == t) bad(s, "not a number");
            e = (char *)q;
        }
        if (e == s->p) bad(s, "not a number");
        s->p = e;
    } else if (isalpha((unsigned char)*s->p)) {
        const char *n = s->p;
        while (isalnum((unsigned char)*s->p)) s->p++;
        v = func(s, n, s->p - n);
    } else {
        s->depth--;
        return bad(s, *s->p ? "unexpected character" : "incomplete");
    }
    for (;;) {
        if (eat(s, "!")) v = fact(s, v);
        else if (eat(s, "\xc2\xb2")) v *= v;
        else if (eat(s, "\xc2\xb3")) v = v * v * v;
        else if (eat(s, "\xc2\xb0")) v = v * M_PI / 180 / (s->c->degrees ? M_PI / 180 : 1);
        else break;
    }
    s->depth--;
    return v;
}

static int starts_value(struct st *s) {
    ws(s);
    return *s->p == '(' || isalpha((unsigned char)*s->p) || !strncmp(s->p, "\xcf\x80", 2) ||
        !strncmp(s->p, "\xe2\x88\x9a", 3);
}

// 15% of 80
static int is_of(const char *p) {
    return p[0] == 'o' && p[1] == 'f' && !isalnum((unsigned char)p[2]) && p[2] != '_' && p[2] != '(';
}

static double expr(struct st *s, int prec) {  // 1 or, 2 xor/and, 3 shifts, 4 + -, 5 * / %, 6 power
    double a = prim(s), pct;
    while (!s->c->error) {
        ws(s);
        const char *p = s->p;
        // 20% is a percentage, 20 % 3 a remainder
        if (*p == '%' && prec < 7) {
            const char *q = p + 1;
            while (isspace((unsigned char)*q)) q++;
            if (!*q || is_of(q) || strchr("+-*/),;%", *q) || !strncmp(q, "\xc3\x97", 2) || !strncmp(q, "\xc3\xb7", 2)) {
                s->p++;
                a /= 100;
                continue;
            }
        }
        // 50 + 10% = 55
        if (prec < 4 && (*p == '+' || *p == '-' || !strncmp(p, "\xe2\x88\x92", 3))) {
            int neg = *p != '+';
            s->p += *p == '+' || *p == '-' ? 1 : 3;
            const char *q0 = s->p;
            double b = expr(s, 4);
            const char *q = s->p;
            while (q > q0 && isspace((unsigned char)q[-1])) q--;
            pct = q > q0 && q[-1] == '%' &&
                    strspn(q0 + strspn(q0, " "), "0123456789.") + strspn(q0, " ") == (size_t)(q - 1 - q0)
                ? a * b
                : b;
            a = neg ? a - pct : a + pct;
        } else if (prec < 6 && p[0] == '*' && p[1] == '*') {
            s->p += 2;
            a = pow(a, expr(s, 5));
        } else if (prec < 6 && *p == '^') {
            s->p++;
            a = pow(a, expr(s, 5));
        } else if (prec < 5 && (*p == '*' || !strncmp(p, "\xc3\x97", 2) || !strncmp(p, "\xc2\xb7", 2))) {
            s->p += *p == '*' ? 1 : 2;
            a *= expr(s, 5);
        } else if (prec < 5 && (*p == '/' || !strncmp(p, "\xc3\xb7", 2))) {
            s->p += *p == '/' ? 1 : 2;
            double b = expr(s, 5);
            a = b ? a / b : bad(s, "division by zero");
        } else if (prec < 5 && *p == '%') {
            s->p++;
            double b = expr(s, 5);
            a = b ? fmod(a, b) : bad(s, "division by zero");
        } else if (prec < 3 && !strncmp(p, "<<", 2)) {
            s->p += 2;
            a = (double)((long long)a << (int)expr(s, 3));
        } else if (prec < 3 && !strncmp(p, ">>", 2)) {
            s->p += 2;
            a = (double)((long long)a >> (int)expr(s, 3));
        } else if (prec < 2 && *p == '&') {
            s->p++;
            a = (double)((long long)a & (long long)expr(s, 2));
        } else if (prec < 1 && *p == '|') {
            s->p++;
            a = (double)((long long)a | (long long)expr(s, 1));
        } else if (prec < 5 && is_of(p)) {
            s->p += 2;
            a *= expr(s, 5);
        } else if (prec < 5 && starts_value(s)) a *= expr(s, 5);  // 2(3+4), 2 pi
        else break;
    }
    return a;
}

double calc_eval(struct calc *c, const char *t) {
    struct st s = { t, c, 0 };
    c->error = NULL;
    double v = expr(&s, 0);
    ws(&s);
    if (*s.p && !c->error) c->error = *s.p == ')' ? "too many )" : "unexpected character";
    if (!c->error && !isfinite(v)) c->error = isnan(v) ? "undefined" : "too large";
    if (!c->error) c->ans = v;
    return c->error ? 0 : v;
}

char *calc_format(double v, char *o, int n) {
    if (v == 0) v = 0;
    double a = fabs(v);
    if (a != 0 && (a >= 1e15 || a < 1e-7)) {
        snprintf(o, n, "%.10g", v);
        return o;
    }
    if (a == floor(a) && a < 1e15) {
        snprintf(o, n, "%.0f", v);
        return o;
    }
    int d = a >= 1 ? 12 - (int)floor(log10(a)) - 1 : 12 - (int)floor(log10(a)) - 1;
    if (d < 0) d = 0;
    if (d > 18) d = 18;
    snprintf(o, n, "%.*f", d, v);
    if (strchr(o, '.')) {
        char *e = o + strlen(o) - 1;
        while (*e == '0') *e-- = 0;
        if (*e == '.') *e = 0;
    }
    return o;
}
