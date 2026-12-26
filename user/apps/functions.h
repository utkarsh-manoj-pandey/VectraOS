// SPDX-License-Identifier: GPL-3.0-or-later
// All functions of Sheets. Part of formula.c. The letters after the arguments say what a function wants: n number, t
// text, b yes or no, v any value, e also errors, r range or list (R: also when it is an error); the last letter goes
// for all further values, "rv+": the last two take turns.
#define F(name)                                           \
    static __attribute__((noinline)) struct val f_##name( \
        struct val *a __attribute__((unused)), int n __attribute__((unused)))
#define L(name)       static __attribute__((noinline)) struct val l_##name(const struct fnode *q)
#define X             (a[0].n)
#define ARG(i, other) (n > (i) ? a[i].n : (other))

// ---- counting and adding ------------------------------------------------------------------------
struct agg {
    double sum, lost, min, max, prod, sq;
    long n, all;
    struct val err;
};

static void agg_num(struct agg *g, double d) {
    double t = g->sum + d;
    g->lost += fabs(g->sum) >= fabs(d) ? (g->sum - t) + d : (d - t) + g->sum;
    g->sum = t;
    if (!g->n || d < g->min) g->min = d;
    if (!g->n || d > g->max) g->max = d;
    g->prod *= d;
    g->sq += d * d;
    g->n++;
}

static struct agg agg(struct val *a, int n, bool shown) {  // shown: without the rows that a filter hides
    struct agg g = { .prod = 1 };
    struct val v;
    for (int i = 0; i < n; i++) {
        if (a[i].t != V_RANGE && a[i].t != V_ARRAY) {
            double d;
            if (a[i].t == V_NONE) continue;
            g.all++;
            if (a[i].t == V_ERR) {
                if (g.err.t != V_ERR) g.err = a[i];
            } else if (to_num(a[i], &d)) agg_num(&g, d);
            else if (g.err.t != V_ERR) g.err = er(E_VALUE);
            continue;
        }
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            if (shown && w.w) {
                const struct wrow *q = w.w->row[w.v.g.r0 + w.r];
                if (q->filtered) continue;
                const struct wcell *k = cell_at(w.w, w.v.g.r0 + w.r, w.v.g.c0 + w.c);
                if (k && k->t == V_FORM && !strncasecmp(k->f->src, "SUBTOTAL(", 9)) continue;
            }
            g.all++;
            if (v.t == V_NUM) agg_num(&g, v.n);
            else if (v.t == V_ERR && g.err.t != V_ERR) g.err = v;
        }
    }
    g.sum += g.lost;
    return g;
}

static struct val agg_val(const struct agg *g, int what) {  // the numbers of SUBTOTAL
    if (what == 2) return num(g->n);
    if (what == 3) return num(g->all);
    if (g->err.t == V_ERR) return g->err;
    double var = g->n ? (g->sq - g->sum * g->sum / g->n) : 0;
    if (var < 0) var = 0;
    switch (what) {
    case 1: return g->n ? num(g->sum / g->n) : er(E_DIV);
    case 4: return num(g->max);
    case 5: return num(g->min);
    case 6: return num(g->n ? g->prod : 0);
    case 7: return g->n > 1 ? num(sqrt(var / (g->n - 1))) : er(E_DIV);
    case 8: return g->n ? num(sqrt(var / g->n)) : er(E_DIV);
    case 9: return num(g->sum);
    case 10: return g->n > 1 ? num(var / (g->n - 1)) : er(E_DIV);
    case 11: return g->n ? num(var / g->n) : er(E_DIV);
    }
    return er(E_VALUE);
}

F(SUM) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 9);
}

F(AVERAGE) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 1);
}

F(COUNT) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 2);
}

F(COUNTA) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 3);
}

F(MAX) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 4);
}

F(MIN) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 5);
}

F(PRODUCT) {
    struct agg g = agg(a, n, false);
    return agg_val(&g, 6);
}

F(SUMSQ) {
    struct agg g = agg(a, n, false);
    return g.err.t == V_ERR ? g.err : num(g.sq);
}

F(SUBTOTAL) {
    int w = (int)X
    % 100;
    if (w < 1 || w > 11) return er(E_VALUE);
    struct agg g = agg(a + 1, n - 1, true);
    if (w == 7 || w == 8 || w == 10 || w == 11) {
        double mid = g.n ? g.sum / g.n : 0, s = 0;
        struct val v;
        for (int i = 1; i < n; i++) {
            struct walk k = walk(a[i]);
            while (step(&k, &v))
                if (v.t == V_NUM && !(k.w && k.w->row[k.v.g.r0 + k.r]->filtered)) s += (v.n - mid) * (v.n - mid);
        }
        g.sq = s;
        g.sum = 0;
    }
    return agg_val(&g, w);
}

F(COUNTBLANK) {
    int r, c;
    dims(&a[0], &r, &c);
    double all = (double)r * c;
    struct val v;
    struct walk w = walk(a[0]);
    while (step(&w, &v))
        if (!(v.t == V_TEXT && !*v.s)) all--;
    return num(all);
}

F(SUMPRODUCT) {
    int R = 1, C = 1, r, c;
    for (int i = 0; i < n; i++) {
        dims(&a[i], &r, &c);
        if (i && (r != R || c != C)) return er(E_VALUE);
        R = r;
        C = c;
    }
    int ur = 0, uc = 0;
    for (int i = 0; i < n; i++) {
        struct val u = used(a[i]);
        dims(&u, &r, &c);
        ur = MAX(ur, r);
        uc = MAX(uc, c);
    }
    struct agg g = { .prod = 1 };
    for (r = 0; r < ur; r++)
        for (c = 0; c < uc; c++) {
            double p = 1;
            for (int i = 0; i < n; i++) {
                struct val v = at(&a[i], r, c);
                if (v.t == V_ERR) return v;
                p *= v.t == V_NUM || (n == 1 && v.t == V_BOOL) ? v.n : 0;
            }
            agg_num(&g, p);
        }
    return num(g.sum + g.lost);
}

// ---- conditions ---------------------------------------------------------------------------------
static bool wild(const char *p, const char *s, bool whole) {  // * and ?, ~ before a sign that means itself
    const char *star = NULL, *back = NULL;
    for (;;) {
        if (*p == '*') {
            star = ++p;
            back = s;
            continue;
        }
        if (!*p && (!whole || !*s)) return true;
        u32 x, y;
        int i = utf8_get(p, &x), j = utf8_get(s, &y);
        bool ok = j > 0 && i > 0;
        if (ok && *p == '~' && p[1] && strchr("*?~", p[1])) {
            ok = p[1] == *s;
            i = 2;
        } else if (ok && *p != '?') ok = lower_cp(x) == lower_cp(y);
        if (ok) {
            p += i;
            s += j;
            continue;
        }
        if (!star || !*back) return false;
        back += utf8_get(back, &y);
        s = back;
        p = star;
    }
}

struct crit {
    int op;
    struct val v;
    bool wild;
};

static struct crit crit(struct val v) {
    struct crit c = { .op = '=' };
    v = scalar(v);
    if (v.t == V_NONE) v = num(0);
    c.v = v;
    if (v.t != V_TEXT) return c;
    const char *s = v.s;
    if (!strncmp(s, "<>", 2)) {
        c.op = 'n';
        s += 2;
    } else if (!strncmp(s, "<=", 2)) {
        c.op = 'l';
        s += 2;
    } else if (!strncmp(s, ">=", 2)) {
        c.op = 'g';
        s += 2;
    } else if (*s && strchr("=<>", *s)) c.op = *s++;
    if (!*s) {
        c.v = NONE;
        return c;
    }
    c.v = *s == '\'' ? txt(s) : typed(s, NULL);
    if (c.v.t == V_TEXT) c.wild = strpbrk(s, "*?~") && (c.op == '=' || c.op == 'n');
    return c;
}

static bool fits(const struct crit *c, const struct val *v) {
    if (c->v.t == V_NONE)
        return c->op == '=' ? v->t == V_NONE || (v->t == V_TEXT && !*v->s) : c->op == 'n' && v->t != V_NONE;
    if (v->t != c->v.t) return c->op == 'n';
    if (c->wild) return wild(c->v.s, v->s, true) == (c->op == '=');
    int k = cmp_vals(v, &c->v);
    return c->op == '=' ? k == 0
        : c->op == 'n'  ? k != 0
        : c->op == '<'  ? k < 0
        : c->op == '>'  ? k > 0
        : c->op == 'l'  ? k <= 0
                        : k >= 0;
}

// a: range, condition, range, condition …; k as in SUBTOTAL
static struct val ifs(const struct val *what, struct val *a, int n, int k) {
    if (n % 2) return er(E_VALUE);
    int R, C, r, c, ur = 1, uc = 1;
    dims(&a[0], &R, &C);
    struct crit *q = tmp(n / 2 * sizeof(*q));
    bool blank = true;
    for (int i = 0; i < n; i += 2) {
        dims(&a[i], &r, &c);
        if (r != R || c != C) return er(E_VALUE);
        struct val u = used(a[i]);
        dims(&u, &r, &c);
        ur = MAX(ur, r);
        uc = MAX(uc, c);
        q[i / 2] = crit(a[i + 1]);
        if (!fits(&q[i / 2], &NONE)) blank = false;
    }
    struct val w = NONE;
    if (what) {
        w = *what;
        if (w.t == V_RANGE) {
            w.g.r1 = MIN(w.g.r0 + R, MAXROW) - 1;
            w.g.c1 = MIN(w.g.c0 + C, MAXCOL) - 1;
            struct val u = used(w);
            dims(&u, &r, &c);
            if (blank) {
                ur = MAX(ur, r);
                uc = MAX(uc, c);
            }
        }
        dims(&w, &r, &c);
        if (r != R || c != C) return er(E_VALUE);
    }
    struct agg g = { .prod = 1 };
    double count = blank ? (double)R * C - (double)ur * uc : 0;
    for (r = 0; r < ur; r++)
        for (c = 0; c < uc; c++) {
            bool ok = true;
            for (int i = 0; i < n && ok; i += 2) {
                struct val v = at(&a[i], r, c);
                ok = fits(&q[i / 2], &v);
            }
            if (!ok) continue;
            count++;
            if (!what) continue;
            struct val v = at(&w, r, c);
            if (v.t == V_NUM) agg_num(&g, v.n);
            else if (v.t == V_ERR && g.err.t != V_ERR) g.err = v;
        }
    if (!what) return num(count);
    g.sum += g.lost;
    return agg_val(&g, k);
}

F(COUNTIF) { return ifs(NULL, a, 2, 0); }
F(COUNTIFS) { return ifs(NULL, a, n, 0); }
F(SUMIF) { return ifs(n > 2 ? &a[2] : &a[0], a, 2, 9); }
F(AVERAGEIF) { return ifs(n > 2 ? &a[2] : &a[0], a, 2, 1); }
F(SUMIFS) { return ifs(&a[0], a + 1, n - 1, 9); }
F(AVERAGEIFS) { return ifs(&a[0], a + 1, n - 1, 1); }
F(MAXIFS) { return ifs(&a[0], a + 1, n - 1, 4); }
F(MINIFS) { return ifs(&a[0], a + 1, n - 1, 5); }

// ---- mathematics --------------------------------------------------------------------------------
#define M1(name, expr)    \
    F(name) {             \
        double x = X;     \
        return num(expr); \
    }
// clang-format off
M1(ABS, fabs(x)) M1(SIGN, (x > 0) - (x < 0)) M1(EXP, exp(x)) M1(INT, floor(x)) M1(SIN, sin(x)) M1(COS, cos(x))
M1(TAN, tan(x)) M1(ASIN, asin(x)) M1(ACOS, acos(x)) M1(ATAN, atan(x)) M1(SINH, sinh(x)) M1(COSH, cosh(x))
M1(TANH, tanh(x)) M1(DEGREES, x * 180 / M_PI) M1(RADIANS, x * M_PI / 180) M1(SQRT, sqrt(x))

M1(LN, x > 0 ? log(x) : NAN) M1(LOG10, x > 0 ? log10(x) : NAN)
    // clang-format on
    // 2.9999999999 is 3
    static double toward(double x, bool up) {
    double r = round(x);
    if (fabs(x - r) <= 1e-9 * MAX(1, fabs(x) * 1e-3)) return r;
    return up ? ceil(x) : floor(x);
}

static double cut(double x, int d, bool away) {
    double p = pow(10, abs(d)), y = d < 0 ? fabs(x) / p : fabs(x) * p, r = toward(y, away);
    r = d < 0 ? r * p : r / p;
    return x < 0 ? -r : r;
}

F(PI) { return num(M_PI); }
F(ATAN2) { return a[0].n || a[1].n ? num(atan2(a[1].n, a[0].n)) : er(E_DIV); }
F(POWER) { return oper('^', a[0], a[1]); }

F(LOG) {
    double b = ARG(1, 10);
    return X
    > 0 && b > 0 && b != 1 ? num(log(X) / log(b)) : er(E_NUM);
}

F(MOD) {
    double y = a[1].n;
    if (!y) return er(E_DIV);
    double r = X
    -y *floor(X / y);
    if (fabs(r - y) < 1e-13 * fabs(y)) r = 0;
    return num(r);
}

F(QUOTIENT) { return a[1].n ? num(trunc(X / a[1].n)) : er(E_DIV); }
F(ROUND) { return num(round_dec(X, ARG(1, 0))); }
F(ROUNDUP) { return num(cut(X, ARG(1, 0), true)); }
F(ROUNDDOWN) { return num(cut(X, ARG(1, 0), false)); }
F(TRUNC) { return num(cut(X, ARG(1, 0), false)); }

F(MROUND) {
    double m = a[1].n;
    return m ? X
    *m < 0 ? er(E_NUM) : num(round_dec(floor(X / m + 0.5 + 1e-12) * m, 12)) : num(0);
}

F(CEILING) {
    double m = ARG(1, 1);
    return !m ? num(0) : X
    > 0 && m < 0 ? er(E_NUM) : num(round_dec(toward(X / m, true) * m, 12));
}

F(FLOOR) {
    double m = ARG(1, 1);
    return !m ? er(E_DIV) : X
    > 0 && m < 0 ? er(E_NUM) : num(round_dec(toward(X / m, false) * m, 12));
}

F(EVEN) {
    double r = ceil(fabs(X) / 2) * 2;
    return num(X < 0 ? -r : r);
}

F(ODD) {
    double r = ceil((fabs(X) - 1) / 2) * 2 + 1;
    if (r < 1) r = 1;
    return num(X < 0 ? -r : r);
}

F(FACT) {
    double r = 1;
    if (X < 0 || X > 170) return er(E_NUM);
    for (int i = 2; i <= (int)X; i++) r *= i;
    return num(r);
}

F(COMBIN) {
    double k = floor(a[1].n), m = floor(X), r = 1;
    if (k < 0 || m < k || m > 1e9) return er(E_NUM);
    if (k > m - k) k = m - k;
    if (k > 1e6) return er(E_NUM);
    for (int i = 1; i <= k; i++) r = r * (m - k + i) / i;
    return num(floor(r + 0.5));
}

F(PERMUT) {
    double k = floor(a[1].n), m = floor(X), r = 1;
    if (k < 0 || m < k || k > 1000) return er(E_NUM);
    for (int i = 0; i < k; i++) r *= m - i;
    return num(r);
}

static double gcd2(double x, double y) {
    while (y) {
        double t = fmod(x, y);
        x = y;
        y = t;
    }
    return x;
}

F(GCD) {
    double g = 0;
    struct val v;
    for (int i = 0; i < n; i++) {
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            double d;
            if (v.t == V_ERR) return v;
            if (!to_num(v, &d) || d < 0) return er(E_NUM);
            g = gcd2(floor(d), g);
        }
    }
    return num(g);
}

F(LCM) {
    double g = 1;
    struct val v;
    for (int i = 0; i < n; i++) {
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            double d;
            if (v.t == V_ERR) return v;
            if (!to_num(v, &d) || d < 0) return er(E_NUM);
            d = floor(d);
            if (!d) return num(0);
            g = g / gcd2(g, d) * d;
        }
    }
    return num(g);
}

static double dice(void) {
    static u64 s;
    if (!s && (getrandom(&s, sizeof(s), 0) != sizeof(s) || !s)) s = 88172645463325252ull;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return (s >> 11) / 9007199254740992.0;
}

F(RAND) { return num(dice()); }

F(RANDBETWEEN) {
    double lo = ceil(X), hi = floor(a[1].n);
    return lo > hi ? er(E_NUM) : num(lo + floor(dice() * (hi - lo + 1)));
}

// ---- statistics ---------------------------------------------------------------------------------
static int by_size(const void *x, const void *y) {
    double a = *(const double *)x, b = *(const double *)y;
    return a < b ? -1 : a > b;
}

static double *gather(struct val *a, int n, int *count, struct val *err, bool sort) {  // all numbers of the ranges
    int k = 0, cap = 256;
    double *d = tmp(cap * sizeof(*d));
    struct val v;
    *err = NONE;
    for (int i = 0; i < n; i++) {
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            double x;
            if (v.t == V_ERR) {
                *err = v;
                return d;
            }
            if (v.t == V_NUM) x = v.n;
            else if (w.one && to_num(v, &x)) {
            } else continue;
            if (k == cap) {
                double *e = tmp(cap * 2 * sizeof(*d));
                memcpy(e, d, cap * sizeof(*d));
                d = e;
                cap *= 2;
            }
            d[k++] = x;
        }
    }
    if (sort) qsort(d, k, sizeof(*d), by_size);
    *count = k;
    return d;
}

#define GATHER(from, cnt, sort)                            \
    int k = 0;                                             \
    struct val bad;                                        \
    double *d = gather(a + (from), (cnt), &k, &bad, sort); \
    if (bad.t == V_ERR) return bad

static struct val spread_of(struct val *a, int n, bool sample, bool root) {
    GATHER(0, n, false);
    if (k < 1 + sample) return er(E_DIV);
    double m = 0, s = 0;
    for (int i = 0; i < k; i++) m += d[i];
    m /= k;
    for (int i = 0; i < k; i++) s += (d[i] - m) * (d[i] - m);
    s /= k - sample;
    return num(root ? sqrt(s) : s);
}

F(STDEV) { return spread_of(a, n, true, true); }
F(STDEVP) { return spread_of(a, n, false, true); }
F(VAR) { return spread_of(a, n, true, false); }
F(VARP) { return spread_of(a, n, false, false); }

F(MEDIAN) {
    GATHER(0, n, true);
    return k ? num(k % 2 ? d[k / 2] : (d[k / 2 - 1] + d[k / 2]) / 2) : er(E_NUM);
}

F(MODE) {
    GATHER(0, n, false);
    double *s = tmp(k * sizeof(*s) + 8);
    memcpy(s, d, k * sizeof(*s));
    qsort(s, k, sizeof(*s), by_size);
    int best = 1;
    for (int i = 0, j; i < k; i = j) {
        for (j = i; j < k && s[j] == s[i]; j++) {}
        best = MAX(best, j - i);
    }
    if (best < 2) return er(E_NA);
    for (int i = 0; i < k; i++) {
        int c = 0;
        double *lo = bsearch(&d[i], s, k, sizeof(*s), by_size);
        while (lo > s && lo[-1] == d[i]) lo--;
        while (lo + c < s + k && lo[c] == d[i]) c++;
        if (c == best) return num(d[i]);
    }
    return er(E_NA);
}

F(LARGE) {
    GATHER(0, 1, true);
    int i = ceil(a[1].n);
    return i < 1 || i > k ? er(E_NUM) : num(d[k - i]);
}

F(SMALL) {
    GATHER(0, 1, true);
    int i = ceil(a[1].n);
    return i < 1 || i > k ? er(E_NUM) : num(d[i - 1]);
}

static struct val part(double *d, int k, double p) {
    if (!k || p < 0 || p > 1) return er(E_NUM);
    double x = p * (k - 1);
    int i = x;
    return num(i + 1 < k ? d[i] + (x - i) * (d[i + 1] - d[i]) : d[k - 1]);
}

F(PERCENTILE) {
    GATHER(0, 1, true);
    return part(d, k, a[1].n);
}

F(QUARTILE) {
    GATHER(0, 1, true);
    return part(d, k, floor(a[1].n) / 4);
}

F(RANK) {
    GATHER(1, 1, false);
    int r = 1;
    bool found = false, up = ARG(2, 0);
    for (int i = 0; i < k; i++) {
        if (d[i] == X) found = true;
        else if (up ? d[i] < X : d[i] > X) r++;
    }
    return found ? num(r) : er(E_NA);
}

F(GEOMEAN) {
    GATHER(0, n, false);
    double s = 0;
    for (int i = 0; i < k; i++) {
        if (d[i] <= 0) return er(E_NUM);
        s += log(d[i]);
    }
    return k ? num(exp(s / k)) : er(E_NUM);
}

F(HARMEAN) {
    GATHER(0, n, false);
    double s = 0;
    for (int i = 0; i < k; i++) {
        if (d[i] <= 0) return er(E_NUM);
        s += 1 / d[i];
    }
    return k ? num(k / s) : er(E_NUM);
}

struct pairs {
    double n, x, y, xx, yy, xy;
    struct val err;
};

static struct pairs pairs(struct val ys, struct val xs) {
    struct pairs p = { 0 };
    int r, c, R, C;
    dims(&ys, &r, &c);
    dims(&xs, &R, &C);
    if (r * (double)c != R * (double)C) {
        p.err = er(E_NA);
        return p;
    }
    struct val uy = used(ys), ux = used(xs);
    int a, b;
    dims(&uy, &a, &b);
    dims(&ux, &R, &C);
    long m = MIN((long)a * b, (long)R * C);
    int cx = xs.t == V_RANGE ? xs.g.c1 - xs.g.c0 + 1 : C;
    for (int pass = 0; pass < 2; pass++) {
        double mx = p.n ? p.x / p.n : 0, my = p.n ? p.y / p.n : 0;
        if (pass) p.xx = p.yy = p.xy = 0;
        for (long i = 0; i < m; i++) {
            struct val y = at(&ys, i / c, i % c), x = at(&xs, i / cx, i % cx);
            if (y.t == V_ERR || x.t == V_ERR) {
                p.err = y.t == V_ERR ? y : x;
                return p;
            }
            if (y.t != V_NUM || x.t != V_NUM) continue;
            if (!pass) {
                p.n++;
                p.x += x.n;
                p.y += y.n;
            } else {
                p.xx += (x.n - mx) * (x.n - mx);
                p.yy += (y.n - my) * (y.n - my);
                p.xy += (x.n - mx) * (y.n - my);
            }
        }
    }
    if (!p.n) p.err = er(E_DIV);
    return p;
}

F(CORREL) {
    struct pairs p = pairs(a[0], a[1]);
    return p.err.t == V_ERR ? p.err : p.xx * p.yy > 0 ? num(p.xy / sqrt(p.xx * p.yy)) : er(E_DIV);
}

F(SLOPE) {
    struct pairs p = pairs(a[0], a[1]);
    return p.err.t == V_ERR ? p.err : p.xx ? num(p.xy / p.xx) : er(E_DIV);
}

F(INTERCEPT) {
    struct pairs p = pairs(a[0], a[1]);
    return p.err.t == V_ERR ? p.err : p.xx ? num(p.y / p.n - p.xy / p.xx * p.x / p.n) : er(E_DIV);
}

F(FORECAST) {
    struct pairs p = pairs(a[1], a[2]);
    return p.err.t == V_ERR ? p.err : p.xx ? num(p.y / p.n + p.xy / p.xx * (X - p.x / p.n)) : er(E_DIV);
}

static double phi(double z) { return erfc(-z / M_SQRT2) / 2; }

static double phi_inv(double p) {
    double lo = -40, hi = 40;
    for (int i = 0; i < 200; i++) {
        double m = (lo + hi) / 2;
        if (phi(m) < p) lo = m;
        else hi = m;
    }
    return (lo + hi) / 2;
}

F(NORMDIST) {
    double z = (X - a[1].n) / a[2].n;
    return a[2].n <= 0 ? er(E_NUM) : num(a[3].n ? phi(z) : exp(-z * z / 2) / (a[2].n * sqrt(2 * M_PI)));
}

F(NORMSDIST) { return num(ARG(1, 1) ? phi(X) : exp(-X * X / 2) / sqrt(2 * M_PI)); }

F(NORMINV) {
    return X
    <= 0 || X
    >= 1 || a[2].n <= 0 ? er(E_NUM) : num(a[1].n + a[2].n * phi_inv(X));
}

F(NORMSINV) {
    return X
    <= 0 || X
    >= 1 ? er(E_NUM) : num(phi_inv(X));
}

// ---- yes and no ---------------------------------------------------------------------------------
static struct val logic(struct val *a, int n, int what) {
    int t = 0, all = 0;
    struct val v;
    for (int i = 0; i < n; i++) {
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            bool b;
            if (v.t == V_ERR) return v;
            if (v.t == V_NONE || (v.t == V_TEXT && !w.one)) continue;
            if (!to_bool(v, &b)) return er(E_VALUE);
            all++;
            t += b;
        }
    }
    if (!all) return er(E_VALUE);
    return yes(what == 0 ? t == all : what == 1 ? t > 0 : t % 2);
}

F(AND) { return logic(a, n, 0); }
F(OR) { return logic(a, n, 1); }
F(XOR) { return logic(a, n, 2); }
F(NOT) { return yes(!X); }
F(TRUE) { return yes(true); }
F(FALSE) { return yes(false); }

static struct val kid(const struct fnode *q, int i) {
    int k = q->a;
    while (i-- && k) k = K.f->ast[k].next;
    return k ? ev(k) : NONE;
}

L(IF) {
    int n = q->s;
    struct val c = kid(q, 0);
    if (K.arr && multi(&c)) {
        struct val y = used(kid(q, 1)), z = n > 2 ? used(kid(q, 2)) : yes(false);
        c = used(c);
        int R, C, r, k;
        dims(&c, &R, &C);
        if (multi(&y)) {
            dims(&y, &r, &k);
            R = MAX(R, r);
            C = MAX(C, k);
        }
        if (multi(&z)) {
            dims(&z, &r, &k);
            R = MAX(R, r);
            C = MAX(C, k);
        }
        struct varr *o = arr_new(R, C);
        if (!o) return er(E_NUM);
        for (r = 0; r < R; r++)
            for (k = 0; k < C; k++) {
                struct val v = spread(&c, r, k);
                bool b;
                o->v[r * C + k] = v.t == V_ERR ? v : !to_bool(v, &b) ? er(E_VALUE) : spread(b ? &y : &z, r, k);
            }
        return arr_val(o);
    }
    c = scalar(c);
    bool b;
    if (c.t == V_ERR) return c;
    if (!to_bool(c, &b)) return er(E_VALUE);
    if (!b && n < 3) return yes(false);
    return kid(q, b ? 1 : 2);
}

static struct val if_bad(const struct fnode *q, bool only_na) {
    struct val v = kid(q, 0);
    if (K.arr && multi(&v)) {
        v = used(v);
        int R, C;
        dims(&v, &R, &C);
        struct varr *o = arr_new(R, C);
        if (!o) return er(E_NUM);
        struct val z = kid(q, 1);
        for (int i = 0; i < R; i++)
            for (int j = 0; j < C; j++) {
                struct val x = at(&v, i, j);
                o->v[i * C + j] = x.t == V_ERR && (!only_na || x.n == E_NA) ? spread(&z, i, j) : x;
            }
        return arr_val(o);
    }
    struct val s = scalar(v);
    return s.t == V_ERR && (!only_na || s.n == E_NA) ? kid(q, 1) : v;
}

L(IFERROR) { return if_bad(q, false); }
L(IFNA) { return if_bad(q, true); }

L(IFS) {
    if (q->s % 2) return er(E_VALUE);
    for (int i = 0; i < q->s; i += 2) {
        struct val c = scalar(kid(q, i));
        bool b;
        if (c.t == V_ERR) return c;
        if (!to_bool(c, &b)) return er(E_VALUE);
        if (b) return kid(q, i + 1);
    }
    return er(E_NA);
}

L(SWITCH) {
    struct val x = scalar(kid(q, 0));
    if (x.t == V_ERR) return x;
    int i = 1;
    for (; i + 1 < q->s; i += 2) {
        struct val c = scalar(kid(q, i));
        if (c.t == V_ERR) return c;
        if (!cmp_vals(&x, &c)) return kid(q, i + 1);
    }
    return i < q->s ? kid(q, i) : er(E_NA);
}

L(CHOOSE) {
    struct val x = turn(kid(q, 0), 'n');
    if (x.t == V_ERR) return x;
    return x.n < 1 || x.n >= q->s ? er(E_VALUE) : kid(q, (int)x.n);
}

F(ISBLANK) { return yes(a[0].t == V_NONE); }
F(ISNUMBER) { return yes(a[0].t == V_NUM); }
F(ISTEXT) { return yes(a[0].t == V_TEXT); }
F(ISNONTEXT) { return yes(a[0].t != V_TEXT); }
F(ISLOGICAL) { return yes(a[0].t == V_BOOL); }
F(ISERROR) { return yes(a[0].t == V_ERR); }
F(ISERR) { return yes(a[0].t == V_ERR && a[0].n != E_NA); }
F(ISNA) { return yes(a[0].t == V_ERR && a[0].n == E_NA); }
F(ISEVEN) { return yes(fmod(trunc(fabs(X)), 2) == 0); }
F(ISODD) { return yes(fmod(trunc(fabs(X)), 2) == 1); }
F(NA) { return er(E_NA); }
F(N) { return a[0].t == V_NUM || a[0].t == V_BOOL ? num(X) : num(0); }
F(T) { return a[0].t == V_TEXT ? a[0] : txt(""); }
F(TYPE) { return num(a[0].t == V_TEXT ? 2 : a[0].t == V_BOOL ? 4 : a[0].t == V_ERR ? 16 : 1); }

F(ISFORMULA) {
    if (a[0].t != V_RANGE || a[0].sh >= K.b->ns) return er(E_VALUE);
    const struct wcell *c = cell_at(K.b->s[a[0].sh], a[0].g.r0, a[0].g.c0);
    return yes(c && c->t == V_FORM);
}

// ---- texts --------------------------------------------------------------------------------------
static int chars(const char *s) {
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

static const char *skip(const char *s, double k) {
    u32 c;
    while (k >= 1 && *s) {
        s += utf8_get(s, &c);
        k--;
    }
    return s;
}

static struct val map_text(const char *s, int how) {
    struct str o = { 0 };
    bool in = false;
    for (int l; *s; s += l) {
        u32 c;
        l = utf8_get(s, &c);
        u32 lo = lower_cp(c), up = upper_cp(c);
        bool letter = lo != up;
        u32 r = how == 0 ? lo : how == 1 ? up : in ? lo : up;
        if (how == 2) in = letter || c == '\'';
        char b[8];
        put(&o, b, utf8_put(b, r));
    }
    return taken(&o);
}

F(LEN) { return num(chars(a[0].s)); }
F(LOWER) { return map_text(a[0].s, 0); }
F(UPPER) { return map_text(a[0].s, 1); }
F(PROPER) { return map_text(a[0].s, 2); }

F(LEFT) {
    double k = ARG(1, 1);
    return k < 0 ? er(E_VALUE) : txtn(a[0].s, skip(a[0].s, k) - a[0].s);
}

F(RIGHT) {
    double k = ARG(1, 1);
    return k < 0 ? er(E_VALUE) : txt(skip(a[0].s, MAX(0, chars(a[0].s) - floor(k))));
}

F(MID) {
    if (a[1].n < 1 || a[2].n < 0) return er(E_VALUE);
    const char *s = skip(a[0].s, floor(a[1].n) - 1);
    return txtn(s, skip(s, a[2].n) - s);
}

F(TRIM) {
    struct str o = { 0 };
    for (const char *s = a[0].s; *s; s++) {
        if (*s == ' ' && (!o.n || s[1] == ' ' || !s[1])) {
            if (o.n && s[1] && s[1] != ' ') put(&o, " ", 1);
            continue;
        }
        put(&o, s, 1);
    }
    while (o.n && o.b[o.n - 1] == ' ') o.b[--o.n] = 0;
    return taken(&o);
}

F(CLEAN) {
    struct str o = { 0 };
    for (const char *s = a[0].s; *s; s++)
        if ((u8)*s >= 32) put(&o, s, 1);
    return taken(&o);
}

F(CONCATENATE) {
    struct str o = { 0 };
    for (int i = 0; i < n; i++) put(&o, a[i].s, -1);
    return taken(&o);
}

static struct val join(const char *sep, bool skip_empty, struct val *a, int n) {
    struct str o = { 0 };
    struct val v;
    bool first = true;
    for (int i = 0; i < n; i++) {
        if (!skip_empty && *sep && multi(&a[i])) {
            struct val u = used(a[i]);
            int R, C;
            dims(&u, &R, &C);
            for (int r = 0; r < R; r++)
                for (int c = 0; c < C; c++) {
                    v = at(&u, r, c);
                    if (v.t == V_ERR) {
                        free(o.b);
                        return v;
                    }
                    if (!first) put(&o, sep, -1);
                    first = false;
                    put(&o, to_text(v), -1);
                }
            continue;
        }
        struct walk w = walk(a[i]);
        while (step(&w, &v)) {
            if (v.t == V_ERR) {
                free(o.b);
                return v;
            }
            const char *t = to_text(v);
            if (skip_empty && !*t) continue;
            if (!first) put(&o, sep, -1);
            first = false;
            put(&o, t, -1);
            if (o.n > 1 << 20) {
                free(o.b);
                return er(E_VALUE);
            }
        }
    }
    return taken(&o);
}

F(CONCAT) { return join("", true, a, n); }
F(TEXTJOIN) { return join(a[0].s, a[1].n, a + 2, n - 2); }
F(EXACT) { return yes(!strcmp(a[0].s, a[1].s)); }

F(REPT) {
    struct str o = { 0 };
    if (X < 0 && a[1].n < 0) return er(E_VALUE);
    double k = floor(a[1].n), l = strlen(a[0].s);
    if (k < 0 || k * l > 1 << 20) return er(E_VALUE);
    for (int i = 0; i < k; i++) put(&o, a[0].s, l);
    return taken(&o);
}

F(FIND) {
    double from = ARG(2, 1);
    int len = chars(a[1].s);
    if (from < 1 || from > len + 1) return er(E_VALUE);
    const char *s = skip(a[1].s, from - 1), *p = strstr(s, a[0].s);
    return p ? num(chars(a[1].s) - chars(p) + 1) : er(E_VALUE);
}

F(SEARCH) {
    double from = ARG(2, 1);
    int len = chars(a[1].s);
    if (from < 1 || from > len + 1) return er(E_VALUE);
    int k = floor(from);
    for (const char *s = skip(a[1].s, k - 1);; k++) {
        if (wild(a[0].s, s, false)) return num(k);
        if (!*s) return er(E_VALUE);
        s = skip(s, 1);
    }
}

F(REPLACE) {
    if (a[1].n < 1 || a[2].n < 0) return er(E_VALUE);
    const char *p = skip(a[0].s, floor(a[1].n) - 1), *q = skip(p, a[2].n);
    struct str o = { 0 };
    put(&o, a[0].s, p - a[0].s);
    put(&o, a[3].s, -1);
    put(&o, q, -1);
    return taken(&o);
}

F(SUBSTITUTE) {
    const char *s = a[0].s, *f = a[1].s;
    int l = strlen(f), k = 0;
    double only = ARG(3, 0);
    if (!l) return a[0];
    struct str o = { 0 };
    for (const char *p; (p = strstr(s, f)); s = p + l) {
        put(&o, s, p - s);
        k++;
        bool hit = n < 4 || k == (int)only;
        put(&o, hit ? a[2].s : f, -1);
        if (o.n > 1 << 20) break;
    }
    put(&o, s, -1);
    return taken(&o);
}

F(TEXT) {
    struct val v = a[0];
    double d;
    if (v.t == V_NONE) v = num(0);
    if (v.t == V_TEXT && num_parse(v.s, &d, NULL)) v = num(d);
    char b[600];
    fmt_val(b, sizeof(b), &v, a[1].s, NULL);
    return txtn(b, strlen(b));
}

F(VALUE) {
    double d;
    return to_num(a[0], &d) ? num(d) : er(E_VALUE);
}

F(NUMBERVALUE) {
    char dec = n > 1 && *a[1].s ? *a[1].s : '.', grp = n > 2 && *a[2].s ? *a[2].s : ',';
    struct str o = { 0 };
    for (const char *s = a[0].s; *s; s++)
        if (*s != grp && *s != ' ') put(&o, *s == dec ? "." : s, 1);
    double d;
    bool ok = !o.n || num_parse(o.b, &d, NULL);
    if (!o.n) d = 0;
    free(o.b);
    return ok ? num(d) : er(E_VALUE);
}

F(FIXED) {
    char b[400], f[60];
    int k = CLAMP((int)ARG(1, 2), 0, 20);
    snprintf(f, sizeof(f), "%s%s%.*s", ARG(2, 0) ? "0" : "#,##0", k ? "." : "", k, "00000000000000000000");
    fmt_val(b, sizeof(b), &a[0], f, NULL);
    return txtn(b, strlen(b));
}

F(DOLLAR) {
    char b[400], f[60];
    int k = CLAMP((int)ARG(1, 2), 0, 20);
    snprintf(f, sizeof(f), "\"$\"#,##0%s%.*s", k ? "." : "", k, "00000000000000000000");
    fmt_val(b, sizeof(b), &a[0], f, NULL);
    return txtn(b, strlen(b));
}

static struct val from_cp(double x) {
    if (x < 1 || x > 0x10FFFF || (x >= 0xD800 && x < 0xE000)) return er(E_VALUE);
    char b[8];
    int k = utf8_put(b, (u32)x);
    return txtn(b, k);
}

F(CHAR) {
    return X
    > 255 ? er(E_VALUE) : from_cp(X);
}

F(UNICHAR) { return from_cp(X); }

F(UNICODE) {
    u32 c;
    return utf8_get(a[0].s, &c) ? num(c) : er(E_VALUE);
}

F(HYPERLINK) { return n > 1 ? a[1] : a[0]; }

// ---- looking up ---------------------------------------------------------------------------------
// place in a row or column, -1; type: 0 the same, 1 the same or the next smaller one (sorted), -1 larger (sorted
// downwards), 2/3 smaller/larger without order
static int seek(const struct val *key, const struct val *v, int type, bool last, bool wilds) {
    struct val u = used(*v);
    int R, C;
    dims(&u, &R, &C);
    int n = R == 1 ? C : R, best = -1;
    struct val bv = NONE;
    bool w = wilds && key->t == V_TEXT && strpbrk(key->s, "*?~");
    for (int j = 0; j < n; j++) {
        int i = last ? n - 1 - j : j;
        struct val x = R == 1 ? at(&u, 0, i) : at(&u, i, 0);
        if (x.t != key->t) continue;
        if (w && type == 0) {
            if (wild(key->s, x.s, true)) return i;
            continue;
        }
        int c = cmp_vals(&x, key);
        if (type == 0) {
            if (!c) return i;
        } else if (type == 1) {
            if (c > 0) break;
            best = i;
        } else if (type == -1) {
            if (c < 0) break;
            best = i;
        } else {
            if (!c) return i;
            if ((type == 2 ? c < 0 : c > 0) &&
                (best < 0 || (type == 2 ? cmp_vals(&x, &bv) > 0 : cmp_vals(&x, &bv) < 0))) {
                best = i;
                bv = x;
            }
        }
    }
    return best;
}

// one row or column of it (the other one -1), as a range when it is one
static struct val slice(const struct val *v, int r, int c) {
    int R, C;
    dims(v, &R, &C);
    if (r >= R || c >= C) return er(E_REF);
    if (v->t == V_RANGE) {
        struct val o = *v;
        if (r >= 0) o.g.r0 = o.g.r1 = v->g.r0 + r;
        if (c >= 0) o.g.c0 = o.g.c1 = v->g.c0 + c;
        return o;
    }
    if (r >= 0 && c >= 0) return at(v, r, c);
    int h = r >= 0 ? 1 : R, w = c >= 0 ? 1 : C;
    struct varr *o = arr_new(h, w);
    if (!o) return er(E_NUM);
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) o->v[i * w + j] = at(v, r >= 0 ? r : i, c >= 0 ? c : j);
    return arr_val(o);
}

F(VLOOKUP) {
    int R, C;
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    dims(&a[1], &R, &C);
    int c = floor(a[2].n);
    if (c < 1) return er(E_VALUE);
    if (c > C) return er(E_REF);
    struct val col = slice(&a[1], -1, 0);
    int i = seek(&key, &col, n > 3 && !a[3].n ? 0 : 1, false, true);
    return i < 0 ? er(E_NA) : slice(&a[1], i, c - 1);
}

F(HLOOKUP) {
    int R, C;
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    dims(&a[1], &R, &C);
    int r = floor(a[2].n);
    if (r < 1) return er(E_VALUE);
    if (r > R) return er(E_REF);
    struct val row = slice(&a[1], 0, -1);
    int i = seek(&key, &row, n > 3 && !a[3].n ? 0 : 1, false, true);
    return i < 0 ? er(E_NA) : slice(&a[1], r - 1, i);
}

F(MATCH) {
    int R, C;
    dims(&a[1], &R, &C);
    if (R > 1 && C > 1) return er(E_NA);
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    double t = ARG(2, 1);
    int i = seek(&key, &a[1], t > 0 ? 1 : t < 0 ? -1 : 0, false, true);
    return i < 0 ? er(E_NA) : num(i + 1);
}

F(XMATCH) {
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    double t = ARG(2, 0);
    int i = seek(&key, &a[1], t == -1 ? 2 : t == 1 ? 3 : 0, ARG(3, 1) < 0, t == 2);
    return i < 0 ? er(E_NA) : num(i + 1);
}

F(XLOOKUP) {
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    double t = ARG(4, 0);
    int R, C, r, c;
    dims(&a[1], &R, &C);
    dims(&a[2], &r, &c);
    if (R > 1 && C > 1) return er(E_VALUE);
    bool across = R == 1 && C > 1;
    if (across ? C != c : R != r) return er(E_VALUE);
    int i = seek(&key, &a[1], t == -1 ? 2 : t == 1 ? 3 : 0, ARG(5, 1) < 0, t == 2);
    if (i < 0) return n > 3 && a[3].t != V_NONE ? a[3] : er(E_NA);
    return across ? slice(&a[2], r == 1 ? 0 : -1, i) : slice(&a[2], i, c == 1 ? 0 : -1);
}

F(LOOKUP) {
    int R, C;
    dims(&a[1], &R, &C);
    struct val vec = R > 1 && C > 1 ? (C > R ? slice(&a[1], 0, -1) : slice(&a[1], -1, 0)) : a[1],
               res = n > 2 ? a[2]
        : R > 1 && C > 1   ? (C > R ? slice(&a[1], R - 1, -1) : slice(&a[1], -1, C - 1))
                           : a[1];
    struct val key = a[0].t == V_NONE ? num(0) : a[0];
    int i = seek(&key, &vec, 1, false, false);
    if (i < 0) return er(E_NA);
    dims(&res, &R, &C);
    return R == 1 ? slice(&res, 0, i) : slice(&res, i, 0);
}

F(INDEX) {
    int R, C;
    dims(&a[0], &R, &C);
    int r = floor(a[1].n), c = floor(ARG(2, 0));
    if (n < 3 && R == 1) {
        c = r;
        r = 1;
    }
    if (r < 0 || c < 0) return er(E_VALUE);
    if (r > R || c > C) return er(E_REF);
    if (!r && !c) return a[0];
    if (!c && C == 1) c = 1;
    if (!r && R == 1) r = 1;
    return slice(&a[0], r - 1, c - 1);
}

F(OFFSET) {
    if (a[0].t != V_RANGE) return er(E_VALUE);
    struct val v = a[0];
    double r = v.g.r0 + trunc(a[1].n), c = v.g.c0 + trunc(a[2].n),
           h = n > 3 && a[3].n ? trunc(a[3].n) : v.g.r1 - v.g.r0 + 1,
           w = n > 4 && a[4].n ? trunc(a[4].n) : v.g.c1 - v.g.c0 + 1;
    if (h < 0) {
        r += h + 1;
        h = -h;
    }
    if (w < 0) {
        c += w + 1;
        w = -w;
    }
    if (r < 0 || c < 0 || r + h > MAXROW || c + w > MAXCOL) return er(E_REF);
    v.g = (struct area){ r, c, r + h - 1, c + w - 1 };
    return v;
}

F(INDIRECT) {
    struct tok t;
    int e = fm_tok(a[0].s, 0, &t);
    if (t.t == TK_NAME && !a[0].s[e]) return by_name(a[0].s);
    if (t.t != TK_REF || a[0].s[e]) return er(E_REF);
    struct val v = { .t = V_RANGE };
    v.sh = K.sh;
    if (t.shn) {
        v.sh = -1;
        for (int i = 0; i < K.b->ns; i++)
            if (sheet_is(a[0].s + t.sha, t.shn, K.b->s[i]->name)) v.sh = i;
    }
    if (v.sh < 0) return er(E_REF);
    v.g = t.g;
    return v;
}

static struct val place(struct val *a, int n, bool row) {
    if (!n || a[0].t == V_NONE) return num((row ? K.r : K.c) + 1);
    if (a[0].t == V_ERR) return a[0];
    if (a[0].t != V_RANGE) return er(E_VALUE);
    struct area g = a[0].g;
    int k = row ? g.r1 - g.r0 + 1 : g.c1 - g.c0 + 1;
    if (!K.arr || k == 1) return num((row ? g.r0 : g.c0) + 1);
    struct varr *o = arr_new(row ? k : 1, row ? 1 : k);
    if (!o) return er(E_NUM);
    for (int i = 0; i < k; i++) o->v[i] = num((row ? g.r0 : g.c0) + i + 1);
    return arr_val(o);
}

F(ROW) { return place(a, n, true); }
F(COLUMN) { return place(a, n, false); }

F(ROWS) {
    int r, c;
    dims(&a[0], &r, &c);
    return num(r);
}

F(COLUMNS) {
    int r, c;
    dims(&a[0], &r, &c);
    return num(c);
}

F(TRANSPOSE) {
    struct val u = used(a[0]);
    int R, C;
    dims(&u, &R, &C);
    struct varr *o = arr_new(C, R);
    if (!o) return er(E_NUM);
    for (int r = 0; r < R; r++)
        for (int c = 0; c < C; c++) o->v[c * R + r] = at(&u, r, c);
    return arr_val(o);
}

F(ADDRESS) {
    int r = X
    , c = a[1].n, k = ARG(2, 1);
    if (r < 1 || c < 1 || r > MAXROW || c > MAXCOL) return er(E_VALUE);
    char b[8];
    col_name(b, c - 1);
    struct str o = { 0 };
    if (n > 4 && *a[4].s) put_sheet(&o, a[4].s);
    putf(&o, "%s%s%s%d", k == 1 || k == 3 ? "$" : "", b, k == 1 || k == 2 ? "$" : "", r);
    return taken(&o);
}

// ---- days ---------------------------------------------------------------------------------------
struct ymd {
    int y, m, d, w;
};

static struct ymd ymd(double n) {
    struct ymd q;
    day_split(n, &q.y, &q.m, &q.d, &q.w);
    return q;
}

static int month_len(int y, int m) { return day_num(y, m + 1, 1) - day_num(y, m, 1); }

static double now_num(void) {
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    return day_num(m.tm_year + 1900, m.tm_mon + 1, m.tm_mday) + (m.tm_hour * 3600 + m.tm_min * 60 + m.tm_sec) / 86400.0;
}

F(NOW) { return num(now_num()); }
F(TODAY) { return num(floor(now_num())); }

F(DATE) {
    double y = floor(X);
    if (y < 0 || y > 9999) return er(E_NUM);
    if (y < 1900) y += 1900;
    double d = day_num(y, CLAMP(a[1].n, -20000, 20000), 1) + floor(a[2].n) - 1;
    return d < 0 ? er(E_NUM) : num(d);
}

F(TIME) {
    double t = floor(X) * 3600 + floor(a[1].n) * 60 + floor(a[2].n);
    return t < 0 ? er(E_NUM) : num(fmod(t, 86400) / 86400);
}

#define D1(name, expr)                                  \
    F(name) {                                           \
        if (X < 0 || X > 2958466) return er(E_NUM);     \
        struct ymd q = ymd(X);                          \
        (void)q;                                        \
        double s = floor((X - floor(X)) * 86400 + 0.5); \
        (void)s;                                        \
        return num(expr);                               \
    }
// clang-format off
D1(YEAR, q.y) D1(MONTH, q.m) D1(DAY, q.d) D1(HOUR, fmod(floor(s / 3600), 24)) D1(MINUTE, fmod(floor(s / 60), 60))

D1(SECOND, fmod(s, 60))
    // clang-format on
    F(WEEKDAY) {
    int w = ymd(X).w, t = ARG(1, 1);
    if (X < 0) return er(E_NUM);
    if (t == 1) return num(w + 1);
    if (t == 2) return num((w + 6) % 7 + 1);
    if (t == 3) return num((w + 6) % 7);
    if (t >= 11 && t <= 17) return num((w - (t - 10) % 7 + 7) % 7 + 1);
    return er(E_NUM);
}

static double iso_week(double d) {
    d = floor(d);
    double thu = d - (ymd(d).w + 6) % 7 + 3;
    return floor((thu - day_num(ymd(thu).y, 1, 1)) / 7) + 1;
}

F(ISOWEEKNUM) { return num(iso_week(X)); }

F(WEEKNUM) {
    int t = ARG(1, 1);
    if (t == 21) return num(iso_week(X));
    int first = t == 1 || t == 17 ? 0 : t == 2 || t == 11 ? 1 : t - 10;
    double j = day_num(ymd(X).y, 1, 1);
    return num(floor((floor(X) - j + (ymd(j).w - first + 7) % 7) / 7) + 1);
}

static double months(double d, double k) {
    struct ymd q = ymd(d);
    int m = q.m + (int)k, y = q.y + (m > 0 ? (m - 1) / 12 : -((12 - m) / 12));
    m = ((m - 1) % 12 + 12) % 12 + 1;
    return day_num(y, m, MIN(q.d, month_len(y, m)));
}

F(EDATE) { return fabs(a[1].n) > 1e5 ? er(E_NUM) : num(months(floor(X), trunc(a[1].n))); }

F(EOMONTH) {
    if (fabs(a[1].n) > 1e5) return er(E_NUM);
    struct ymd q = ymd(X);
    return num(day_num(q.y, q.m + (int)trunc(a[1].n) + 1, 1) - 1);
}

F(DAYS) { return num(floor(X) - floor(a[1].n)); }

F(DATEVALUE) {
    double d;
    const char *f;
    return num_parse(a[0].s, &d, &f) && fmt_date(f) ? num(floor(d)) : er(E_VALUE);
}

F(TIMEVALUE) {
    double d;
    const char *f;
    return num_parse(a[0].s, &d, &f) && fmt_date(f) ? num(d - floor(d)) : er(E_VALUE);
}

F(DATEDIF) {
    double x = floor(X), y = floor(a[1].n);
    if (x > y) return er(E_NUM);
    struct ymd p = ymd(x), q = ymd(y);
    int m = (q.y - p.y) * 12 + q.m - p.m - (q.d < p.d);
    const char *u = a[2].s;
    if (!strcasecmp(u, "D")) return num(y - x);
    if (!strcasecmp(u, "M")) return num(m);
    if (!strcasecmp(u, "Y")) return num(m / 12);
    if (!strcasecmp(u, "YM")) return num(m % 12);
    if (!strcasecmp(u, "MD")) return num(y - months(x, m));
    if (!strcasecmp(u, "YD")) return num(y - months(x, m / 12 * 12));
    return er(E_NUM);
}

static bool day_off(double d, const struct val *list) {
    int w = ymd(d).w;
    if (w == 0 || w == 6) return true;
    if (!list) return false;
    struct walk k = walk(*list);
    struct val v;
    while (step(&k, &v))
        if (v.t == V_NUM && floor(v.n) == d) return true;
    return false;
}

F(NETWORKDAYS) {
    double x = floor(X), y = floor(a[1].n), c = 0;
    int s = 1;
    if (x > y) {
        double t = x;
        x = y;
        y = t;
        s = -1;
    }
    if (y - x > 1e6) return er(E_NUM);
    for (double d = x; d <= y; d++) c += !day_off(d, n > 2 ? &a[2] : NULL);
    return num(c * s);
}

F(WORKDAY) {
    double d = floor(X), k = trunc(a[1].n);
    int s = k < 0 ? -1 : 1;
    if (fabs(k) > 1e5) return er(E_NUM);
    while (k) {
        d += s;
        if (d < 0) return er(E_NUM);
        if (!day_off(d, n > 2 ? &a[2] : NULL)) k -= s;
    }
    return num(d);
}

F(YEARFRAC) {
    double x = floor(MIN(X, a[1].n)), y = floor(MAX(X, a[1].n));
    int t = ARG(2, 0);
    struct ymd p = ymd(x), q = ymd(y);
    if (t == 0 || t == 4) {
        int d1 = MIN(p.d, 30), d2 = t == 4 ? MIN(q.d, 30) : q.d == 31 && d1 == 30 ? 30 : q.d;
        return num(((q.y - p.y) * 360 + (q.m - p.m) * 30 + d2 - d1) / 360.0);
    }
    if (t == 1) {
        double len = (day_num(q.y + 1, 1, 1) - day_num(p.y, 1, 1)) / (q.y - p.y + 1);
        return num((y - x) / len);
    }
    return t == 2 ? num((y - x) / 360) : t == 3 ? num((y - x) / 365) : er(E_NUM);
}

// ---- money --------------------------------------------------------------------------------------
static double pmt(double r, double k, double pv, double fv, bool start) {
    if (!r) return -(pv + fv) / k;
    double q = pow(1 + r, k);
    return -(pv * q + fv) * r / ((q - 1) * (start ? 1 + r : 1));
}

static double fv_of(double r, double k, double p, double pv, bool start) {
    if (!r) return -(pv + p * k);
    double q = pow(1 + r, k);
    return -(pv * q + p * (start ? 1 + r : 1) * (q - 1) / r);
}

F(PMT) { return a[1].n ? num(pmt(X, a[1].n, a[2].n, ARG(3, 0), ARG(4, 0))) : er(E_NUM); }
F(FV) { return num(fv_of(X, a[1].n, a[2].n, ARG(3, 0), ARG(4, 0))); }

F(PV) {
    double r = X
    , k = a[1].n, p = a[2].n, fv = ARG(3, 0);
    if (!r) return num(-(fv + p * k));
    double q = pow(1 + r, k);
    return num(-(fv + p * (ARG(4, 0) ? 1 + r : 1) * (q - 1) / r) / q);
}

F(NPER) {
    double r = X
    , p = a[1].n, pv = a[2].n, fv = ARG(3, 0);
    if (!r) return p ? num(-(pv + fv) / p) : er(E_NUM);
    double z = p * (ARG(4, 0) ? 1 + r : 1) / r, u = (z - fv) / (z + pv);
    return u > 0 ? num(log(u) / log(1 + r)) : er(E_NUM);
}

static double ipmt(double r, double per, double k, double pv, double fv, bool start) {
    double p = pmt(r, k, pv, fv, start), i = fv_of(r, per - 1, p, pv, start) * r;
    return start ? per == 1 ? 0 : i / (1 + r) : i;
}

F(IPMT) {
    double per = a[1].n, k = a[2].n;
    return per < 1 || per > k ? er(E_NUM) : num(ipmt(X, per, k, a[3].n, ARG(4, 0), ARG(5, 0)));
}

F(PPMT) {
    double per = a[1].n, k = a[2].n;
    return per < 1 || per > k
        ? er(E_NUM)
        : num(pmt(X, k, a[3].n, ARG(4, 0), ARG(5, 0)) - ipmt(X, per, k, a[3].n, ARG(4, 0), ARG(5, 0)));
}

static struct val cum(struct val *a, bool back) {
    double r = X
    , k = a[1].n, pv = a[2].n, from = a[3].n, to = a[4].n, sum = 0;
    bool st = a[5].n;
    if (r <= 0 || k <= 0 || pv <= 0 || from < 1 || to < from || to > k || to > 1e6) return er(E_NUM);
    for (double i = from; i <= to; i++)
        sum += back ? pmt(r, k, pv, 0, st) - ipmt(r, i, k, pv, 0, st) : ipmt(r, i, k, pv, 0, st);
    return num(sum);
}

F(CUMIPMT) { return cum(a, false); }
F(CUMPRINC) { return cum(a, true); }

F(RATE) {
    double k = X
    , p = a[1].n, pv = a[2].n, fv = ARG(3, 0), r = n > 5 ? a[5].n : 0.1;
    bool s = ARG(4, 0);
    if (k <= 0) return er(E_NUM);
    double r0 = r, f0, r1 = r * 1.1 + 1e-4, f1;
    f0 = fv + -fv_of(r0, k, p, pv, s);
    f1 = fv - fv_of(r1, k, p, pv, s);
    for (int i = 0; i < 100; i++) {
        if (f1 == f0) break;
        double r2 = r1 - f1 * (r1 - r0) / (f1 - f0);
        if (r2 <= -1) r2 = (r1 - 0.999) / 2;
        r0 = r1;
        f0 = f1;
        r1 = r2;
        f1 = fv - fv_of(r1, k, p, pv, s);
        if (!isfinite(f1)) break;
        if (fabs(r1 - r0) < 1e-13) break;
    }
    return isfinite(f1) && fabs(f1) < 1e-4 * MAX(1, fabs(pv) + fabs(fv) + fabs(p)) ? num(r1) : er(E_NUM);
}

F(NPV) {
    double r = X
    , s = 0;
    int i = 1;
    struct val v;
    if (r <= -1) return er(E_NUM);
    for (int k = 1; k < n; k++) {
        struct walk w = walk(a[k]);
        while (step(&w, &v)) {
            if (v.t == V_ERR) return v;
            if (v.t == V_NUM) s += v.n / pow(1 + r, i++);
        }
    }
    return num(s);
}

F(IRR) {
    GATHER(0, 1, false);
    bool pos = false, neg = false;
    for (int i = 0; i < k; i++) {
        pos |= d[i] > 0;
        neg |= d[i] < 0;
    }
    if (!pos || !neg) return er(E_NUM);
    double lo = -0.9999, hi = 10, flo = 0;
    for (int i = 0; i < k; i++) flo += d[i] / pow(1 + lo, i);
    double fh = 0;
    for (int i = 0; i < k; i++) fh += d[i] / pow(1 + hi, i);
    while (flo * fh > 0 && hi < 1e6) {
        hi *= 10;
        fh = 0;
        for (int i = 0; i < k; i++) fh += d[i] / pow(1 + hi, i);
    }
    if (flo * fh > 0) return er(E_NUM);
    for (int j = 0; j < 200; j++) {
        double m = (lo + hi) / 2, f = 0;
        for (int i = 0; i < k; i++) f += d[i] / pow(1 + m, i);
        if (f * flo > 0) {
            lo = m;
            flo = f;
        } else hi = m;
    }
    return num((lo + hi) / 2);
}

F(SLN) { return a[2].n ? num((X - a[1].n) / a[2].n) : er(E_DIV); }

F(EFFECT) {
    double k = floor(a[1].n);
    return X
    <= 0 || k < 1 ? er(E_NUM) : num(pow(1 + X / k, k) - 1);
}

F(NOMINAL) {
    double k = floor(a[1].n);
    return X
    <= 0 || k < 1 ? er(E_NUM) : num((pow(X + 1, 1 / k) - 1) * k);
}
#undef X
#undef F
#undef L

static const struct fdef FN[] = {
    { { "ABS", "number", "n", 1, 1, "The number without its sign" }, f_ABS },
    { { "ACOS", "number", "n", 1, 1, "The angle whose cosine this is" }, f_ACOS },
    { { "ADDRESS", "row, column, [kind], [a1], [sheet]", "nnnbt", 2, 5, "The name of a cell as text" }, f_ADDRESS },
    { { "AND", "condition, …", "r", 1, -1, "TRUE when all conditions are true" }, f_AND },
    { { "ASIN", "number", "n", 1, 1, "The angle whose sine this is" }, f_ASIN },
    { { "ATAN", "number", "n", 1, 1, "The angle whose tangent this is" }, f_ATAN },
    { { "ATAN2", "x, y", "nn", 2, 2, "The angle of a point" }, f_ATAN2 },
    { { "AVERAGE", "number, …", "r", 1, -1, "The mean of all numbers" }, f_AVERAGE },
    { { "AVERAGEIF", "range, condition, [averages]", "rvr", 2, 3, "The mean of the cells that meet a condition" },
        f_AVERAGEIF },
    { { "AVERAGEIFS", "averages, range, condition, …", "rrv+", 3, -1,
          "The mean of the cells that meet all conditions" },
        f_AVERAGEIFS },
    { { "CEILING", "number, [step]", "n", 1, 2, "Up to the next multiple" }, f_CEILING },
    { { "CHAR", "number", "n", 1, 1, "The letter with this number" }, f_CHAR },
    { { "CHOOSE", "number, first, second, …", "v", 2, -1, "The value at this place in the list" }, NULL, l_CHOOSE },
    { { "CLEAN", "text", "t", 1, 1, "Without signs that cannot be printed" }, f_CLEAN },
    { { "COLUMN", "[cell]", "R", 0, 1, "The number of the column" }, f_COLUMN },
    { { "COLUMNS", "range", "r", 1, 1, "How many columns a range has" }, f_COLUMNS },
    { { "COMBIN", "all, chosen", "n", 2, 2, "How many ways there are to choose" }, f_COMBIN },
    { { "CONCAT", "text, …", "r", 1, -1, "All texts in one" }, f_CONCAT },
    { { "CONCATENATE", "text, …", "t", 1, -1, "All texts in one" }, f_CONCATENATE },
    { { "CORREL", "range, range", "r", 2, 2, "How closely two lists belong together, -1 to 1" }, f_CORREL },
    { { "COS", "angle", "n", 1, 1, "Cosine of an angle in radians" }, f_COS },
    { { "COSH", "number", "n", 1, 1, "Hyperbolic cosine" }, f_COSH },
    { { "COUNT", "value, …", "R", 1, -1, "How many numbers there are" }, f_COUNT },
    { { "COUNTA", "value, …", "R", 1, -1, "How many cells are not empty" }, f_COUNTA },
    { { "COUNTBLANK", "range", "r", 1, 1, "How many cells are empty" }, f_COUNTBLANK },
    { { "COUNTIF", "range, condition", "rv", 2, 2, "How many cells meet a condition, for example \">5\"" }, f_COUNTIF },
    { { "COUNTIFS", "range, condition, …", "rv+", 2, -1, "How many rows meet all conditions" }, f_COUNTIFS },
    { { "CUMIPMT", "rate, periods, present, first, last, start", "n", 6, 6,
          "The interest of several payments together" },
        f_CUMIPMT },
    { { "CUMPRINC", "rate, periods, present, first, last, start", "n", 6, 6,
          "What several payments pay back together" },
        f_CUMPRINC },
    { { "DATE", "year, month, day", "n", 3, 3, "A day" }, f_DATE },
    { { "DATEDIF", "start, end, unit", "nnt", 3, 3, "Time between two days in \"D\", \"M\" or \"Y\"" }, f_DATEDIF },
    { { "DATEVALUE", "text", "t", 1, 1, "The day that a text names" }, f_DATEVALUE },
    { { "DAY", "date", "n", 1, 1, "The day of the month" }, f_DAY },
    { { "DAYS", "end, start", "n", 2, 2, "Days between two dates" }, f_DAYS },
    { { "DEGREES", "angle", "n", 1, 1, "From radians to degrees" }, f_DEGREES },
    { { "DOLLAR", "number, [digits]", "n", 1, 2, "As text with a dollar sign" }, f_DOLLAR },
    { { "EDATE", "date, months", "n", 2, 2, "The same day some months later" }, f_EDATE },
    { { "EFFECT", "rate, periods", "n", 2, 2, "Yearly interest with compounding" }, f_EFFECT },
    { { "EOMONTH", "date, months", "n", 2, 2, "The last day of a month" }, f_EOMONTH },
    { { "EVEN", "number", "n", 1, 1, "Up to the next even number" }, f_EVEN },
    { { "EXACT", "text, text", "t", 2, 2, "TRUE when both are the same, with capitals" }, f_EXACT },
    { { "EXP", "number", "n", 1, 1, "e to the power of the number" }, f_EXP },
    { { "FACT", "number", "n", 1, 1, "1 × 2 × 3 × … × the number" }, f_FACT },
    { { "FALSE", "", "v", 0, 0, "No" }, f_FALSE },
    { { "FIND", "what, text, [start]", "ttn", 2, 3, "Where a text begins inside another, with capitals" }, f_FIND },
    { { "FIXED", "number, [digits], [no commas]", "nnb", 1, 3, "As text with this many digits" }, f_FIXED },
    { { "FLOOR", "number, [step]", "n", 1, 2, "Down to the next multiple" }, f_FLOOR },
    { { "FORECAST", "x, known y, known x", "nrr", 3, 3, "The value on the straight line through the points" },
        f_FORECAST },
    { { "FV", "rate, periods, payment, [present], [start]", "n", 3, 5, "What savings are worth in the end" }, f_FV },
    { { "GCD", "number, …", "r", 1, -1, "Greatest common divisor" }, f_GCD },
    { { "GEOMEAN", "number, …", "r", 1, -1, "Geometric mean" }, f_GEOMEAN },
    { { "HARMEAN", "number, …", "r", 1, -1, "Harmonic mean" }, f_HARMEAN },
    { { "HLOOKUP", "what, table, row, [nearest]", "vrnb", 3, 4, "Looks in the first row, gives a cell below" },
        f_HLOOKUP },
    { { "HOUR", "time", "n", 1, 1, "The hour, 0 to 23" }, f_HOUR },
    { { "HYPERLINK", "address, [text]", "t", 1, 2, "A link" }, f_HYPERLINK },
    { { "IF", "condition, then, [else]", "v", 2, 3, "One value or the other" }, NULL, l_IF },
    { { "IFERROR", "value, instead", "v", 2, 2, "Something else when there is an error" }, NULL, l_IFERROR },
    { { "IFNA", "value, instead", "v", 2, 2, "Something else when it was not found" }, NULL, l_IFNA },
    { { "IFS", "condition, value, …", "v", 2, -1, "The value after the first condition that is true" }, NULL, l_IFS },
    { { "INDEX", "range, row, [column]", "rnn", 2, 3, "The cell at this place of a range" }, f_INDEX },
    { { "INDIRECT", "text", "t", 1, 1, "The cell that a text names" }, f_INDIRECT },
    { { "INT", "number", "n", 1, 1, "Down to a whole number" }, f_INT },
    { { "INTERCEPT", "known y, known x", "r", 2, 2, "Where the straight line through the points crosses the y axis" },
        f_INTERCEPT },
    { { "IPMT", "rate, period, periods, present, [future], [start]", "n", 4, 6, "The interest in one payment" },
        f_IPMT },
    { { "IRR", "values, [guess]", "rn", 1, 2, "The interest rate of a row of payments" }, f_IRR },
    { { "ISBLANK", "value", "e", 1, 1, "TRUE for an empty cell" }, f_ISBLANK },
    { { "ISERR", "value", "e", 1, 1, "TRUE for errors other than #N/A" }, f_ISERR },
    { { "ISERROR", "value", "e", 1, 1, "TRUE for every error" }, f_ISERROR },
    { { "ISEVEN", "number", "n", 1, 1, "TRUE for 2, 4, 6 …" }, f_ISEVEN },
    { { "ISFORMULA", "cell", "R", 1, 1, "TRUE when the cell has a formula" }, f_ISFORMULA },
    { { "ISLOGICAL", "value", "e", 1, 1, "TRUE for TRUE and FALSE" }, f_ISLOGICAL },
    { { "ISNA", "value", "e", 1, 1, "TRUE for #N/A" }, f_ISNA },
    { { "ISNONTEXT", "value", "e", 1, 1, "TRUE for everything but texts" }, f_ISNONTEXT },
    { { "ISNUMBER", "value", "e", 1, 1, "TRUE for a number" }, f_ISNUMBER },
    { { "ISODD", "number", "n", 1, 1, "TRUE for 1, 3, 5 …" }, f_ISODD },
    { { "ISOWEEKNUM", "date", "n", 1, 1, "The week of the year, as used in Europe" }, f_ISOWEEKNUM },
    { { "ISTEXT", "value", "e", 1, 1, "TRUE for a text" }, f_ISTEXT },
    { { "LARGE", "range, place", "rn", 2, 2, "The largest, second largest … number" }, f_LARGE },
    { { "LCM", "number, …", "r", 1, -1, "Least common multiple" }, f_LCM },
    { { "LEFT", "text, [letters]", "tn", 1, 2, "The first letters" }, f_LEFT },
    { { "LEN", "text", "t", 1, 1, "How many letters a text has" }, f_LEN },
    { { "LN", "number", "n", 1, 1, "Natural logarithm" }, f_LN },
    { { "LOG", "number, [base]", "n", 1, 2, "Logarithm" }, f_LOG },
    { { "LOG10", "number", "n", 1, 1, "Logarithm to the base 10" }, f_LOG10 },
    { { "LOOKUP", "what, range, [results]", "vrr", 2, 3, "Looks in a sorted row or column" }, f_LOOKUP },
    { { "LOWER", "text", "t", 1, 1, "In small letters" }, f_LOWER },
    { { "MATCH", "what, range, [kind]", "vrn", 2, 3,
          "The place of a value in a row or column; kind 0: exactly the same" },
        f_MATCH },
    { { "MAX", "number, …", "r", 1, -1, "The largest number" }, f_MAX },
    { { "MAXIFS", "largest of, range, condition, …", "rrv+", 3, -1, "The largest number that meets all conditions" },
        f_MAXIFS },
    { { "MEDIAN", "number, …", "r", 1, -1, "The number in the middle" }, f_MEDIAN },
    { { "MID", "text, start, letters", "tnn", 3, 3, "Letters from the middle" }, f_MID },
    { { "MIN", "number, …", "r", 1, -1, "The smallest number" }, f_MIN },
    { { "MINIFS", "smallest of, range, condition, …", "rrv+", 3, -1, "The smallest number that meets all conditions" },
        f_MINIFS },
    { { "MINUTE", "time", "n", 1, 1, "The minute" }, f_MINUTE },
    { { "MOD", "number, by", "n", 2, 2, "What is left after dividing" }, f_MOD },
    { { "MODE", "number, …", "r", 1, -1, "The number that comes up most" }, f_MODE },
    { { "MODE.SNGL", "number, …", "r", 1, -1, "The number that comes up most" }, f_MODE },
    { { "MONTH", "date", "n", 1, 1, "The month, 1 to 12" }, f_MONTH },
    { { "MROUND", "number, step", "n", 2, 2, "To the nearest multiple" }, f_MROUND },
    { { "N", "value", "v", 1, 1, "The value as a number" }, f_N },
    { { "NA", "", "v", 0, 0, "The error #N/A" }, f_NA },
    { { "NETWORKDAYS", "start, end, [holidays]", "nnr", 2, 3, "Working days between two dates" }, f_NETWORKDAYS },
    { { "NOMINAL", "rate, periods", "n", 2, 2, "Yearly interest without compounding" }, f_NOMINAL },
    { { "NORM.DIST", "x, mean, deviation, cumulative", "nnnb", 4, 4, "Normal distribution" }, f_NORMDIST },
    { { "NORM.INV", "probability, mean, deviation", "n", 3, 3, "The way back from NORM.DIST" }, f_NORMINV },
    { { "NORM.S.DIST", "z, [cumulative]", "nb", 1, 2, "Standard normal distribution" }, f_NORMSDIST },
    { { "NORM.S.INV", "probability", "n", 1, 1, "The way back from NORM.S.DIST" }, f_NORMSINV },
    { { "NORMDIST", "x, mean, deviation, cumulative", "nnnb", 4, 4, "Normal distribution" }, f_NORMDIST },
    { { "NORMINV", "probability, mean, deviation", "n", 3, 3, "The way back from NORMDIST" }, f_NORMINV },
    { { "NORMSDIST", "z", "n", 1, 1, "Standard normal distribution" }, f_NORMSDIST },
    { { "NORMSINV", "probability", "n", 1, 1, "The way back from NORMSDIST" }, f_NORMSINV },
    { { "NOT", "condition", "b", 1, 1, "The opposite" }, f_NOT },
    { { "NOW", "", "v", 0, 0, "Today and the time" }, f_NOW },
    { { "NPER", "rate, payment, present, [future], [start]", "n", 3, 5, "How many payments it takes" }, f_NPER },
    { { "NPV", "rate, value, …", "nr", 2, -1, "What future payments are worth today" }, f_NPV },
    { { "NUMBERVALUE", "text, [decimal sign], [group sign]", "t", 1, 3, "A number from a text in another notation" },
        f_NUMBERVALUE },
    { { "ODD", "number", "n", 1, 1, "Up to the next odd number" }, f_ODD },
    { { "OFFSET", "cell, rows, columns, [height], [width]", "rn", 3, 5, "A range some rows and columns away" },
        f_OFFSET },
    { { "OR", "condition, …", "r", 1, -1, "TRUE when at least one condition is true" }, f_OR },
    { { "PERCENTILE", "range, share", "rn", 2, 2, "The number below which this share lies" }, f_PERCENTILE },
    { { "PERCENTILE.INC", "range, share", "rn", 2, 2, "The number below which this share lies" }, f_PERCENTILE },
    { { "PERMUT", "all, chosen", "n", 2, 2, "How many ways there are to choose, in order" }, f_PERMUT },
    { { "PI", "", "v", 0, 0, "3.14159…" }, f_PI },
    { { "PMT", "rate, periods, present, [future], [start]", "n", 3, 5, "The payment for a loan" }, f_PMT },
    { { "POWER", "number, power", "n", 2, 2, "A number to a power" }, f_POWER },
    { { "PPMT", "rate, period, periods, present, [future], [start]", "n", 4, 6,
          "The part of a payment that pays the loan back" },
        f_PPMT },
    { { "PRODUCT", "number, …", "r", 1, -1, "All numbers multiplied" }, f_PRODUCT },
    { { "PROPER", "text", "t", 1, 1, "Every Word With A Capital" }, f_PROPER },
    { { "PV", "rate, periods, payment, [future], [start]", "n", 3, 5, "What payments are worth today" }, f_PV },
    { { "QUARTILE", "range, quarter", "rn", 2, 2, "The number below which a quarter, a half … lies" }, f_QUARTILE },
    { { "QUARTILE.INC", "range, quarter", "rn", 2, 2, "The number below which a quarter, a half … lies" }, f_QUARTILE },
    { { "QUOTIENT", "number, by", "n", 2, 2, "Dividing without the rest" }, f_QUOTIENT },
    { { "RADIANS", "angle", "n", 1, 1, "From degrees to radians" }, f_RADIANS },
    { { "RAND", "", "v", 0, 0, "A random number from 0 to 1" }, f_RAND },
    { { "RANDBETWEEN", "from, to", "n", 2, 2, "A random whole number" }, f_RANDBETWEEN },
    { { "RANK", "number, range, [upwards]", "nrn", 2, 3, "The place of a number in a ranking" }, f_RANK },
    { { "RANK.EQ", "number, range, [upwards]", "nrn", 2, 3, "The place of a number in a ranking" }, f_RANK },
    { { "RATE", "periods, payment, present, [future], [start], [guess]", "n", 3, 6, "The interest rate of a loan" },
        f_RATE },
    { { "REPLACE", "text, start, letters, new", "tnnt", 4, 4, "Replaces letters at a place" }, f_REPLACE },
    { { "REPT", "text, times", "tn", 2, 2, "A text several times" }, f_REPT },
    { { "RIGHT", "text, [letters]", "tn", 1, 2, "The last letters" }, f_RIGHT },
    { { "ROUND", "number, [digits]", "n", 1, 2, "Rounded" }, f_ROUND },
    { { "ROUNDDOWN", "number, [digits]", "n", 1, 2, "Rounded towards zero" }, f_ROUNDDOWN },
    { { "ROUNDUP", "number, [digits]", "n", 1, 2, "Rounded away from zero" }, f_ROUNDUP },
    { { "ROW", "[cell]", "R", 0, 1, "The number of the row" }, f_ROW },
    { { "ROWS", "range", "r", 1, 1, "How many rows a range has" }, f_ROWS },
    { { "SEARCH", "what, text, [start]", "ttn", 2, 3, "Where a text begins inside another; * and ? are allowed" },
        f_SEARCH },
    { { "SECOND", "time", "n", 1, 1, "The second" }, f_SECOND },
    { { "SIGN", "number", "n", 1, 1, "-1, 0 or 1" }, f_SIGN },
    { { "SIN", "angle", "n", 1, 1, "Sine of an angle in radians" }, f_SIN },
    { { "SINH", "number", "n", 1, 1, "Hyperbolic sine" }, f_SINH },
    { { "SLN", "price, rest, years", "n", 3, 3, "Even loss of value per year" }, f_SLN },
    { { "SLOPE", "known y, known x", "r", 2, 2, "The slope of the straight line through the points" }, f_SLOPE },
    { { "SMALL", "range, place", "rn", 2, 2, "The smallest, second smallest … number" }, f_SMALL },
    { { "SQRT", "number", "n", 1, 1, "Square root" }, f_SQRT },
    { { "STDEV", "number, …", "r", 1, -1, "Standard deviation of a sample" }, f_STDEV },
    { { "STDEV.P", "number, …", "r", 1, -1, "Standard deviation of everything" }, f_STDEVP },
    { { "STDEV.S", "number, …", "r", 1, -1, "Standard deviation of a sample" }, f_STDEV },
    { { "STDEVP", "number, …", "r", 1, -1, "Standard deviation of everything" }, f_STDEVP },
    { { "SUBSTITUTE", "text, old, new, [which]", "tttn", 3, 4, "Replaces a text inside another" }, f_SUBSTITUTE },
    { { "SUBTOTAL", "function, range, …", "nr", 2, -1,
          "9 sum, 1 mean, 2 count …, only of the rows that a filter shows" },
        f_SUBTOTAL },
    { { "SUM", "number, …", "r", 1, -1, "Adds all numbers" }, f_SUM },
    { { "SUMIF", "range, condition, [sums]", "rvr", 2, 3, "Adds the cells that meet a condition" }, f_SUMIF },
    { { "SUMIFS", "sums, range, condition, …", "rrv+", 3, -1, "Adds the cells that meet all conditions" }, f_SUMIFS },
    { { "SUMPRODUCT", "range, …", "r", 1, -1, "Multiplies row by row and adds the results" }, f_SUMPRODUCT },
    { { "SUMSQ", "number, …", "r", 1, -1, "Adds the squares" }, f_SUMSQ },
    { { "SWITCH", "value, case, result, …, [else]", "v", 3, -1, "The result after the case that fits" }, NULL,
        l_SWITCH },
    { { "T", "value", "v", 1, 1, "The value when it is a text" }, f_T },
    { { "TAN", "angle", "n", 1, 1, "Tangent of an angle in radians" }, f_TAN },
    { { "TANH", "number", "n", 1, 1, "Hyperbolic tangent" }, f_TANH },
    { { "TEXT", "value, format", "vt", 2, 2, "As text in a format, for example \"0.00\" or \"d mmm yyyy\"" }, f_TEXT },
    { { "TEXTJOIN", "between, skip empty, text, …", "tbr", 3, -1, "All texts in one with something between them" },
        f_TEXTJOIN },
    { { "TIME", "hour, minute, second", "n", 3, 3, "A time" }, f_TIME },
    { { "TIMEVALUE", "text", "t", 1, 1, "The time that a text names" }, f_TIMEVALUE },
    { { "TODAY", "", "v", 0, 0, "Today" }, f_TODAY },
    { { "TRANSPOSE", "range", "r", 1, 1, "Rows become columns" }, f_TRANSPOSE },
    { { "TRIM", "text", "t", 1, 1, "Without spaces at the ends and double spaces" }, f_TRIM },
    { { "TRUE", "", "v", 0, 0, "Yes" }, f_TRUE },
    { { "TRUNC", "number, [digits]", "n", 1, 2, "Cut off after this many digits" }, f_TRUNC },
    { { "TYPE", "value", "e", 1, 1, "1 number, 2 text, 4 yes or no, 16 error" }, f_TYPE },
    { { "UNICHAR", "number", "n", 1, 1, "The letter with this Unicode number" }, f_UNICHAR },
    { { "UNICODE", "text", "t", 1, 1, "The Unicode number of the first letter" }, f_UNICODE },
    { { "UPPER", "text", "t", 1, 1, "IN CAPITALS" }, f_UPPER },
    { { "VALUE", "text", "v", 1, 1, "The number that a text shows" }, f_VALUE },
    { { "VAR", "number, …", "r", 1, -1, "Variance of a sample" }, f_VAR },
    { { "VAR.P", "number, …", "r", 1, -1, "Variance of everything" }, f_VARP },
    { { "VAR.S", "number, …", "r", 1, -1, "Variance of a sample" }, f_VAR },
    { { "VARP", "number, …", "r", 1, -1, "Variance of everything" }, f_VARP },
    { { "VLOOKUP", "what, table, column, [nearest]", "vrnb", 3, 4,
          "Looks in the first column, gives a cell to the right; nearest FALSE: exactly the same" },
        f_VLOOKUP },
    { { "WEEKDAY", "date, [kind]", "n", 1, 2, "The day of the week; kind 2: Monday is 1" }, f_WEEKDAY },
    { { "WEEKNUM", "date, [kind]", "n", 1, 2, "The week of the year" }, f_WEEKNUM },
    { { "WORKDAY", "start, days, [holidays]", "nnr", 2, 3, "The day after some working days" }, f_WORKDAY },
    { { "XLOOKUP", "what, range, results, [not found], [kind], [order]", "vrrvnn", 3, 6,
          "Finds a value and gives the one at the same place" },
        f_XLOOKUP },
    { { "XMATCH", "what, range, [kind], [order]", "vrnn", 2, 4, "The place of a value in a row or column" }, f_XMATCH },
    { { "XOR", "condition, …", "r", 1, -1, "TRUE when an odd number of conditions is true" }, f_XOR },
    { { "YEAR", "date", "n", 1, 1, "The year" }, f_YEAR },
    { { "YEARFRAC", "start, end, [kind]", "n", 2, 3, "The time between two days in years" }, f_YEARFRAC },
};

static const int NFN = LEN(FN);
