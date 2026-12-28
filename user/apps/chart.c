// SPDX-License-Identifier: GPL-3.0-or-later
// Charts. The data is loud, everything else is quiet: thin marks, hairlines, one axis, texts in text colours and never
// in the colour of the data.
#include "sheet.h"

const color chart_colors[NPALETTE][8] = { // the first one: neighbours stay apart for eyes that do not see red or green
    { 0xFF257DE0, 0xFFF47230, 0xFF00B894, 0xFFF2A600, 0xFFEE7FAC, 0xFF008A17, 0xFF6A4CE2, 0xFFEC4647 },
    { 0xFF0F4A96, 0xFF257DE0, 0xFF6AABF1, 0xFF1757AC, 0xFF519CED, 0xFF9DC8F7, 0xFF0E3D7E, 0xFF84B9F3 },
    { 0xFF0B5D3B, 0xFF1D9A66, 0xFF6CCB9F, 0xFF137A4F, 0xFF3FB681, 0xFFA3DEC2, 0xFF084A2F, 0xFF89D5B1 },
    { 0xFF9A3412, 0xFFEA6A1F, 0xFFF9B27C, 0xFFC2410C, 0xFFF58F4B, 0xFFFBCBA4, 0xFF7C2D12, 0xFFFABF92 },
    { 0xFF2F3644, 0xFF6B7484, 0xFFA7AEBB, 0xFF4A5262, 0xFF8890A0, 0xFFC5CAD3, 0xFF1D222C, 0xFFB6BCC8 }
};

enum { MAXS = 32, MAXP = 2000 };

// v[s * np + p], NAN = nothing; x the same for the places on the x axis, NULL: 1, 2, 3
struct cdata {
    int ns, np;
    char name[MAXS][60];
    char (*cat)[60];
    double *v, *x;
    char fmt[64];
};

static struct cdata D;

static bool texty(struct book *b, int sh, int r, int c) {
    struct val v = bk_val(b, sh, r, c);
    return v.t == V_TEXT || (v.t == V_NUM && fmt_date(b->fmt[b->xf[xf_at(b->s[sh], r, c)].fmt]));
}

static bool counts(struct book *b, int sh, int r, int c, int dr, int dc, int n) {
    double at = 0;
    for (int i = 0; i < n; i++) {
        struct val v = bk_val(b, sh, r + i * dr, c + i * dc);
        if (v.t != V_NUM && !(i > 2 && v.t != V_ERR)) return false;
        if (v.t != V_NUM) continue;
        if (i && v.n != at + 1) return false;
        at = v.n;
    }
    return true;
}

struct chart *chart_new(struct book *b, int sh, struct area g) {
    struct chart *k = calloc(1, sizeof(*k));
    k->ref = 1;
    k->sh = sh;
    k->w = 380;
    k->h = 240;
    k->legend = true;
    struct area u = area_clip(b->s[sh], g);
    g.r1 = MAX(g.r0, MIN(g.r1, u.r1));
    g.c1 = MAX(g.c0, MIN(g.c1, u.c1));
    while (g.r1 > g.r0) {
        bool any = false;
        for (int c = g.c0; c <= g.c1 && !any; c++) any = bk_val(b, sh, g.r1, c).t != V_NONE;
        if (any) break;
        g.r1--;
    }
    k->data = g;
    int R = g.r1 - g.r0 + 1, C = g.c1 - g.c0 + 1;
    bool corner = bk_val(b, sh, g.r0, g.c0).t == V_NONE;
    if (R > 1) {
        int t = 0;
        for (int c = g.c0 + (C > 1); c <= g.c1; c++) t += texty(b, sh, g.r0, c);
        k->head_row = t > 0 || (corner && C > 1);
    }
    if (C > 1) {
        int t = 0;
        for (int r = g.r0 + (R > 1); r <= g.r1; r++) t += texty(b, sh, r, g.c0);
        k->head_col = t > 0 || corner;
    }
    // 2024, 2025, 2026 are names, not values
    if (!k->head_col && k->head_row && C > 1 && R > 3 && counts(b, sh, g.r0 + 1, g.c0, 1, 0, R - 1)) k->head_col = true;
    if (!k->head_row && k->head_col && R > 1 && C > 3 && counts(b, sh, g.r0, g.c0 + 1, 0, 1, C - 1)) k->head_row = true;
    R -= k->head_row;
    C -= k->head_col;
    k->by_row = C > R && !(R > 6);
    int ns = k->by_row ? R : C, np = k->by_row ? C : R;
    bool dates = false;
    if (k->head_col && !k->by_row) dates = fmt_date(b->fmt[b->xf[xf_at(b->s[sh], g.r1, g.c0)].fmt]);
    k->kind = dates || np > 16 ? CH_LINE : CH_COLUMN;
    k->labels = ns == 1 && np <= 8;
    if (ns == 1 && k->head_row && !k->by_row) {
        struct val v;
        cell_text(b, sh, g.r0, g.c1, k->title, sizeof(k->title), NULL, &v);
    }
    return k;
}

// ---- the series ----------------------------------------------------------------------------------------
struct cset *cset_new(int n) {
    struct cset *s = calloc(1, sizeof(*s) + n * sizeof(s->s[0]));
    s->ref = 1;
    s->n = n;
    for (int i = 0; cset_ref(s, i); i++) cset_ref(s, i)->sh = -1;
    return s;
}

void cset_drop(struct cset *s) {
    if (s && !--s->ref) free(s);
}

struct cset *own_set(struct chart *k) {
    if (k->set && k->set->ref > 1) {
        size_t n = sizeof(struct cset) + k->set->n * sizeof(k->set->s[0]);
        struct cset *s = malloc(n);
        memcpy(s, k->set, n);
        s->ref = 1;
        k->set->ref--;
        k->set = s;
    }
    return k->set;
}

struct cref *cset_ref(struct cset *s, int i) { return !i-- ? &s->cat : i < 3 * s->n ? &s->s[i / 3].at[i % 3] : NULL; }

struct chart *chart_copy(const struct chart *k) {
    struct chart *n = malloc(sizeof(*n));
    *n = *k;
    n->ref = 1;
    if (n->set) n->set->ref++;
    return n;
}

void chart_drop(struct chart *k) {
    if (k && !--k->ref) {
        cset_drop(k->set);
        free(k);
    }
}

static void one_line(char *s) {
    for (; *s; s++)
        if (*s == '\n' || *s == '\r' || *s == '\t') *s = ' ';
}

static int wide(struct area g) { return g.c1 - g.c0 + 1; }
static int tall(struct area g) { return g.r1 - g.r0 + 1; }
static bool cells_at(struct book *b, struct cref *q) {  // only the used part; false: nothing there
    if (q->sh < 0 || q->sh >= b->ns) return q->sh = -1, false;
    q->g = area_clip(b->s[q->sh], q->g);
    return wide(q->g) > 0 && tall(q->g) > 0 ? true : (q->sh = -1, false);
}

int chart_parts(struct book *b, const struct chart *k, struct cser **out, struct cref *cat) {
    int n = 0;
    *out = NULL;
    cat->sh = -1;
    if (k->set) {
        struct cser *s = *out = malloc(k->set->n * sizeof(*s) + 1);
        *cat = k->set->cat;
        cells_at(b, cat);
        for (int i = 0; i < k->set->n; i++) {
            s[n] = k->set->s[i];
            cells_at(b, &s[n].at[CR_X]);
            if (cells_at(b, &s[n].at[CR_VAL])) n++;
        }
        return n;
    }
    if (k->sh < 0 || k->sh >= b->ns) return 0;
    struct area g = area_clip(b->s[k->sh], k->data);
    bool turn = k->by_row, cats = turn ? k->head_row : k->head_col, names = turn ? k->head_col : k->head_row;
    int r0 = g.r0 + k->head_row, c0 = g.c0 + k->head_col, ns = turn ? g.r1 - r0 + 1 : g.c1 - c0 + 1;
    if (g.r1 < r0 || g.c1 < c0) return 0;
    int x = k->kind == CH_SCATTER && !cats && ns > 1;  // points: the first series is the place on the x axis
    if (cats || x)
        *cat = turn ? (struct cref){ k->sh, { x ? r0 : g.r0, c0, x ? r0 : g.r0, g.c1 } }
                    : (struct cref){ k->sh, { r0, x ? c0 : g.c0, g.r1, x ? c0 : g.c0 } };
    n = MIN(ns, 200) - x;
    struct cser *s = *out = calloc(n, sizeof(*s));
    for (int i = 0; i < n; i++) {
        int r = r0 + i + x, c = c0 + i + x;
        s[i].at[CR_VAL] =
            turn ? (struct cref){ k->sh, { r, c0, r, g.c1 } } : (struct cref){ k->sh, { r0, c, g.r1, c } };
        s[i].at[CR_NAME] = !names ? (struct cref){ -1 }
            : turn                ? (struct cref){ k->sh, { r, g.c0, r, g.c0 } }
                                  : (struct cref){ k->sh, { g.r0, c, g.r0, c } };
        s[i].at[CR_X] = k->kind == CH_SCATTER ? *cat : (struct cref){ -1 };
    }
    return n;
}

void chart_name(struct book *b, const struct cser *s, int i, char o[60]) {
    const struct cref *q = &s->at[CR_NAME];
    *o = 0;
    if (q->sh >= 0 && q->sh < b->ns)
        for (int r = q->g.r0; r <= MIN(q->g.r1, q->g.r0 + 3); r++)
            for (int c = q->g.c0; c <= MIN(q->g.c1, q->g.c0 + 3); c++) {
                struct val v;
                char t[60];
                cell_text(b, q->sh, r, c, t, sizeof(t), NULL, &v);
                int n = strlen(o);
                if (*t) snprintf(o + n, 60 - n, "%s%s", n ? " " : "", t);
            }
    else snprintf(o, 60, "%s", s->name);
    one_line(o);
    if (!*o) snprintf(o, 60, "Series %d", i + 1);
}

static bool nth(struct area g, int p, int *r, int *c) {
    *r = g.r0 + p / wide(g);
    *c = g.c0 + p % wide(g);
    return p < (long)wide(g) * tall(g);
}

static void cat_name(struct book *b, const struct cref *q, bool turn, int np, int p,
    char o[60]) {  // several columns of names: one after the other
    struct area g = q->g;
    int deep = turn ? tall(g) : wide(g), n = 0, r, c;
    *o = 0;
    if (deep > 1 && deep < 6 && (turn ? wide(g) : tall(g)) >= np) {
        for (int i = 0; i < deep; i++) {
            char t[60];
            cell_text(b, q->sh, g.r0 + (turn ? i : p), g.c0 + (turn ? p : i), t, sizeof(t), NULL, NULL);
            if (*t) n += snprintf(o + n, 60 - n, "%s%s", n ? " " : "", t);
            if (n > 58) break;
        }
    } else if (nth(g, p, &r, &c)) cell_text(b, q->sh, r, c, o, 60, NULL, NULL);
    one_line(o);
}

static bool collect(struct book *b, const struct chart *k) {
    struct cser *s;
    struct cref cat;
    int all = 0, np = 0, r, c, ns = MIN(chart_parts(b, k, &s, &cat), MAXS);
    bool xs = false;
    D.ns = D.np = 0;
    *D.fmt = 0;
    for (int i = 0; i < ns; i++) {
        struct area g = s[i].at[CR_VAL].g;
        all = MAX(all, (int)MIN((long)wide(g) * tall(g), 1 << 20));
        xs |= s[i].at[CR_X].sh >= 0;
    }
    if (!all) {
        free(s);
        return false;
    }
    int room = MIN(all, MAXP);
    D.v = realloc(D.v, (size_t)ns * room * sizeof(double));
    D.x = realloc(D.x, xs ? (size_t)ns * room * sizeof(double) : 1);
    D.cat = realloc(D.cat, room * sizeof(*D.cat));
    const struct cref *f = &s[0].at[CR_VAL];
    struct ws *w = b->s[f->sh];
    bool turn = tall(f->g) == 1 && wide(f->g) > 1;
    for (int p = 0; p < all && np < MAXP; p++) {
        if (nth(f->g, p, &r, &c)) {
            if (!turn && r < w->nrow && w->row[r] && (w->row[r]->hidden || w->row[r]->filtered)) continue;
            if (turn && c < w->ncol && w->col[c].hidden) continue;
        }
        if (cat.sh >= 0) cat_name(b, &cat, turn, all, p, D.cat[np]);
        else snprintf(D.cat[np], 60, "%d", p + 1);
        for (int i = 0; i < ns; i++) {
            const struct cref *q = &s[i].at[CR_VAL], *x = &s[i].at[CR_X];
            struct val v = { 0 };
            if (nth(q->g, p, &r, &c)) {
                v = bk_val(b, q->sh, r, c);
                if (v.t == V_NUM && !*D.fmt) {
                    const char *z = b->fmt[b->xf[xf_at(b->s[q->sh], r, c)].fmt];
                    if (strcasecmp(z, "General")) snprintf(D.fmt, sizeof(D.fmt), "%s", z);
                }
            }
            D.v[i * room + np] = v.t == V_NUM ? v.n : NAN;
            if (!xs) continue;
            v = (struct val){ .t = V_NUM, .n = p + 1 };
            if (x->sh >= 0) v = nth(x->g, p, &r, &c) ? bk_val(b, x->sh, r, c) : (struct val){ 0 };
            D.x[i * room + np] = v.t == V_NUM ? v.n : NAN;
        }
        np++;
    }
    for (int i = 1; i < ns && np < room; i++) {
        memmove(D.v + i * np, D.v + i * room, np * sizeof(double));
        if (xs) memmove(D.x + i * np, D.x + i * room, np * sizeof(double));
    }
    if (!xs) {
        free(D.x);
        D.x = NULL;
    }
    for (int i = 0; i < ns; i++) chart_name(b, &s[i], i, D.name[i]);
    free(s);
    D.ns = ns;
    D.np = np;
    return np > 0;
}

// ---- other ways to say the same ------------------------------------------------------------------------------
static bool is_at(const struct cref *q, int sh, int r0, int c0, int r1, int c1) {
    return q->sh == sh && q->g.r0 == r0 && q->g.c0 == c0 && q->g.r1 == r1 && q->g.c1 == c1;
}

void chart_fit(struct book *b, struct chart *k) {
    struct cset *s = k->set;
    if (!s) return;
    if (!s->n) {
        cset_drop(s);
        k->set = NULL;
        return;
    }
    const struct cref *f = &s->s[0].at[CR_VAL];
    struct area g = f->g;
    k->sh = f->sh;
    k->data = g;
    bool scat = k->kind == CH_SCATTER, names = s->s[0].at[CR_NAME].sh >= 0,
         ok = f->sh >= 0 && (wide(g) == 1 || tall(g) == 1);
    struct cref cat = scat ? s->s[0].at[CR_X] : s->cat;
    bool cats = cat.sh >= 0, turn = wide(g) > 1;
    if (wide(g) == 1 && tall(g) == 1) turn = s->n > 1 ? s->s[1].at[CR_VAL].g.r0 != g.r0 : cats && cat.g.r0 != g.r0;
    if (scat && !cats && s->n > 1) ok = false;  // the first series would become the places
    if (cats)
        ok &= turn ? is_at(&cat, f->sh, g.r0 - 1, g.c0, g.r0 - 1, g.c1)
                   : is_at(&cat, f->sh, g.r0, g.c0 - 1, g.r1, g.c0 - 1);
    for (int i = 0; i < s->n && ok; i++) {
        const struct cser *q = &s->s[i];
        const struct cref *n = &q->at[CR_NAME], *x = &q->at[CR_X];
        ok &= turn ? is_at(&q->at[CR_VAL], f->sh, g.r0 + i, g.c0, g.r0 + i, g.c1)
                   : is_at(&q->at[CR_VAL], f->sh, g.r0, g.c0 + i, g.r1, g.c0 + i);
        if (names)
            ok &= turn ? is_at(n, f->sh, g.r0 + i, g.c0 - 1, g.r0 + i, g.c0 - 1)
                       : is_at(n, f->sh, g.r0 - 1, g.c0 + i, g.r0 - 1, g.c0 + i);
        else ok &= n->sh < 0 && !*q->name;
        if (scat && cats) ok &= is_at(x, cat.sh, cat.g.r0, cat.g.c0, cat.g.r1, cat.g.c1);
        else ok &= x->sh < 0;
    }
    if (!ok) return;
    int up = turn ? cats : names, left = turn ? names : cats;
    k->data = turn ? (struct area){ g.r0 - up, g.c0 - left, g.r0 + s->n - 1, g.c1 }
                   : (struct area){ g.r0 - up, g.c0 - left, g.r1, g.c0 + s->n - 1 };
    k->head_row = up;
    k->head_col = left;
    k->by_row = turn;
    cset_drop(s);
    k->set = NULL;
}

bool chart_areas(
    struct book *b, struct chart *k, int sh, const char *list) {  // the first area: the names, when it is one column
    struct area g[MAXS];
    int n = 0, at[MAXS];
    while (*list) {
        char t[200];
        int l = 0;
        for (bool q = false; list[l] && (q || !strchr(",;", list[l])); l++) q ^= list[l] == '\'';
        while (l && *list == ' ') list++, l--;
        snprintf(t, sizeof(t), "%.*s", l, list);
        if (n == MAXS) return false;
        at[n] = n ? at[n - 1] : sh;
        if (!ref_area(b, t, &at[n], &g[n])) return false;
        n++;
        list += l + (list[l] != 0);
    }
    if (n < 2) return false;
    bool turn = tall(g[0]) == 1 && wide(g[0]) > 1;
    int len = 0, ns = 0, first = 1;
    for (int i = 0; i < n; i++) {
        struct area u = area_clip(b->s[at[i]], g[i]);
        g[i] = (struct area){ g[i].r0, g[i].c0, MAX(g[i].r0, u.r1), MAX(g[i].c0, u.c1) };
        len = MAX(len, turn ? wide(g[i]) : tall(g[i]));
    }
    bool cats = (turn ? tall(g[0]) : wide(g[0])) == 1, names = false;
    if (!cats) first = 0;
    for (int i = first; i < n; i++) {
        ns += turn ? tall(g[i]) : wide(g[i]);
        names |= texty(b, at[i], g[i].r0, g[i].c0);
    }
    if (ns > 200) return false;
    struct cset *s = cset_new(ns);
#define LESS(a, d)                                                \
    (turn ? (struct area){ (a).r0, (a).c0 + (d), (a).r1, (a).c1 } \
          : (struct area){ (a).r0 + (d), (a).c0, (a).r1, (a).c1 })
    if (cats) s->cat = (struct cref){ at[0], LESS(g[0], names && (turn ? wide(g[0]) : tall(g[0])) == len) };
    for (int i = first, j = 0; i < n; i++)
        for (int m = 0; m < (turn ? tall(g[i]) : wide(g[i])); m++, j++) {
            struct area a = turn ? (struct area){ g[i].r0 + m, g[i].c0, g[i].r0 + m, g[i].c1 }
                                 : (struct area){ g[i].r0, g[i].c0 + m, g[i].r1, g[i].c0 + m };
            if (names) s->s[j].at[CR_NAME] = (struct cref){ at[i], { a.r0, a.c0, a.r0, a.c0 } };
            s->s[j].at[CR_VAL] = (struct cref){ at[i], LESS(a, names) };
            if (k->kind == CH_SCATTER) s->s[j].at[CR_X] = s->cat;
        }
#undef LESS
    k->set = s;
    k->sh = at[first];
    chart_fit(b, k);
    return true;
}

void chart_where(struct book *b, const struct chart *k, int here, struct str *o) {
    const struct cset *s = k->set;
    if (!s) {
        if (k->sh >= 0 && k->sh != here) put_sheet(o, b->s[k->sh]->name);
        put(o, k->sh < 0 ? "deleted" : area_name(k->data), -1);
        return;
    }
    int last = here;
    struct area g = { 0 };
    bool open = false;
    for (int i = -1; i <= s->n; i++) {  // columns side by side are one area
        struct cref q = i < 0 ? k->kind == CH_SCATTER ? s->s[0].at[CR_X] : s->cat
            : i < s->n        ? s->s[i].at[CR_VAL]
                              : (struct cref){ -1 };
        const struct cref *n = i >= 0 && i < s->n ? &s->s[i].at[CR_NAME] : NULL;
        if (n && n->sh == q.sh && q.sh >= 0) {
            struct area z = { MIN(q.g.r0, n->g.r0), MIN(q.g.c0, n->g.c0), MAX(q.g.r1, n->g.r1), MAX(q.g.c1, n->g.c1) };
            if ((long)wide(z) * tall(z) == (long)wide(q.g) * tall(q.g) + (long)wide(n->g) * tall(n->g)) q.g = z;
        }
        if (open && i > 0 && q.sh == last && q.g.r0 == g.r0 && q.g.r1 == g.r1 && q.g.c0 == g.c1 + 1 && tall(g) > 1) {
            g.c1 = q.g.c1;
            continue;
        }
        if (open) put(o, area_name(g), -1);
        open = false;
        if (q.sh < 0) continue;
        if (o->n) put(o, ", ", 2);
        if (q.sh != last && q.sh < b->ns) put_sheet(o, b->s[q.sh]->name);
        last = q.sh;
        g = q.g;
        open = true;
    }
}

void chart_colours(struct chart *k, const color *c) {
    if (!c[0]) return;
    for (int p = 0; p < NPALETTE; p++) {
        bool same = true;
        for (int i = 0; i < 8; i++) same &= !c[i] || (c[i] & 0xFFFFFF) == (chart_colors[p][i] & 0xFFFFFF);
        if (same) {
            k->palette = p;
            return;
        }
    }
    for (int i = 0; i < 8; i++) k->own[i] = c[i] ? RGB(c[i] & 0xFFFFFF) : chart_colors[0][i];
}

static double round_step(double span, int want) {
    if (!(span > 0)) return 1;
    double s = span / MAX(want, 1), p = pow(10, floor(log10(s))), m = s / p;
    return p * (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10);
}

static const char *tick(double v, double top, double step) {  // 0, 1,000, 2,000 or 0, 10K, 20K
    static char o[4][64];
    static int k;
    char *q = o[k = (k + 1) & 3], n[40];
    if (strchr(D.fmt, '%')) {
        snprintf(q, 64, "%s%%", num_str(round_dec(v * 100, 6)));
        return q;
    }
    if (fmt_date(D.fmt)) {
        struct val x = { .t = V_NUM };
        x.n = v;
        fmt_val(q, 64, &x, D.fmt, NULL);
        return q;
    }
    double a = top;
    const char *u = "";
    double d = 1;
    if (a >= 1e12) {
        d = 1e12;
        u = "T";
    } else if (a >= 1e9) {
        d = 1e9;
        u = "B";
    } else if (a >= 1e6) {
        d = 1e6;
        u = "M";
    } else if (a >= 1e4) {
        d = 1e3;
        u = "K";
    }
    int dg = 0;
    double s = step / d;
    while (dg < 6 && fabs(s * pow(10, dg) - round(s * pow(10, dg))) > 1e-6) dg++;
    char f[24];
    snprintf(f, sizeof(f), dg ? "#,##0.%.*s" : "#,##0", dg, "000000");
    struct val x = { .t = V_NUM };
    x.n = fabs(v / d);
    fmt_val(n, sizeof(n), &x, f, NULL);
    const char *neg = v < 0 ? "−" : "",
               *cur = *D.fmt == '"' ? D.fmt + 1
        : !strncmp(D.fmt, "[$", 2)  ? D.fmt + 2
        : *D.fmt == '$'             ? D.fmt
                                    : "";
    int cl = *D.fmt == '$' ? 1 : strcspn(cur, "\"-]");
    if (!strcmp(n, "0") || cl > 4) cl = 0;
    snprintf(q, 64, "%s%.*s%s%s", neg, cl, cur, n, strcmp(n, "0") ? u : "");
    return q;
}

static const char *exact(double v) {
    static char o[80];
    struct val x = { .t = V_NUM };
    x.n = v;
    if (*D.fmt) fmt_val(o, sizeof(o), &x, D.fmt, NULL);
    else {
        char t[40];
        fmt_val(t, sizeof(t), &x, fabs(v - round(v)) < 1e-9 ? "#,##0" : fabs(v) >= 1000 ? "#,##0.0" : "#,##0.##", NULL);
        int n = strlen(t);
        if (n && t[n - 1] == '.') t[n - 1] = 0;
        snprintf(o, sizeof(o), "%s", t);
    }
    return o;
}

struct look {
    struct canvas *c;
    float z, fs;
    color ink, dim, line, paper;
    const color *pal;
};

// the same code draws and finds what is under the pointer
struct tipq {
    bool on, wide;
    float mx, my;
    char *o;
    int size;
    struct rect *mark;
    bool hit;
};

static color hue(const struct look *l, int i) {
    color c = l->pal[i % 8];
    return i < 8 ? c : mix(c, l->paper, 0.35f + 0.25f * MIN(i / 8 - 1, 1));
}

// round at the end of the data (0 top, 1 right, 2 bottom, 3 left), square at the base
static void bar_path(struct canvas *c, struct rect r, float rad, int end, color col) {
    rad = MIN(rad, MIN(r.w, r.h) / 2);
    if (r.w <= 0 || r.h <= 0) return;
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    float a = end == 0 || end == 3 ? rad : 0, b = end == 0 || end == 1 ? rad : 0, d = end == 2 || end == 1 ? rad : 0,
          e = end == 2 || end == 3 ? rad : 0;
    p_begin(c);
    p_move(x0 + a, y0);
    p_line(x1 - b, y0);
    if (b) p_quad(x1, y0, x1, y0 + b);
    p_line(x1, y1 - d);
    if (d) p_quad(x1, y1, x1 - d, y1);
    p_line(x0 + e, y1);
    if (e) p_quad(x0, y1, x0, y1 - e);
    p_line(x0, y0 + a);
    if (a) p_quad(x0, y0, x0 + a, y0);
    p_close();
    p_fill(col);
}

static void found(struct tipq *t, struct rect m, const char *head, const char *line) {
    t->hit = true;
    *t->mark = m;
    snprintf(t->o, t->size, "%s%s%s", head, *head ? "\n" : "", line);
}

static void nothing(const struct look *l, struct rect r, const char *s) {
    if (l->c) text_in(l->c, r, A_CENTER, F_REG, l->fs, s, l->dim);
}

static float curve_y(const double *v, int n, int i) {  // slope at a point, never beyond the points
    if (i <= 0 || i >= n - 1 || isnan(v[i - 1]) || isnan(v[i + 1])) return 0;
    double a = v[i] - v[i - 1], b = v[i + 1] - v[i];
    return a * b <= 0 ? 0 : 2 * a * b / (a + b);
}

static void round_chart(const struct look *l, const struct chart *k, struct rect r, struct tipq *t) {
    double v[64];
    int id[64], n = 0;
    double all = 0;
    for (int p = 0; p < D.np; p++) {
        double x = D.v[p];
        if (isnan(x) || x <= 0) continue;
        all += x;
        if (n < 64) {
            v[n] = x;
            id[n++] = p;
        }
    }
    if (!n || !(all > 0)) {
        nothing(l, r, "There are no positive numbers to show.");
        return;
    }
    // more than eight parts: the small ones together
    if (n > 8) {
        while (n > 7) {
            int m = 0;
            for (int i = 1; i < n; i++)
                if (v[i] < v[m]) m = i;
            memmove(v + m, v + m + 1, (n - m - 1) * sizeof(*v));
            memmove(id + m, id + m + 1, (n - m - 1) * sizeof(*id));
            n--;
        }
        double s = 0;
        for (int i = 0; i < n; i++) s += v[i];
        v[n] = all - s;
        id[n++] = -1;
    }
    bool side = k->legend && r.w > r.h * 1.15f;
    struct rect lg = r, pie = r;
    if (k->legend) {
        if (side) {
            pie = cut_left(&lg, MIN(r.h * 1.1f, r.w * 0.58f));
            cut_left(&lg, 10 * l->z);
        } else {
            lg = cut_bottom(&pie, MIN(r.h * 0.4f, (l->fs * 1.7f) * ((n + 1) / 2)));
        }
    }
    float rad = MIN(pie.w, pie.h) / 2 - 4 * l->z, cx = pie.x + pie.w / 2, cy = pie.y + pie.h / 2,
          in = k->kind == CH_DONUT ? rad * 0.6f : 0, at = -M_PI / 2;
    if (rad < 4) return;
    for (int i = 0; i < n; i++) {
        float w = v[i] / all * 2 * M_PI, e = at + w;
        const char *name = id[i] < 0 ? "Other" : D.cat[id[i]];
        if (t->on) {
            float dx = t->mx - cx, dy = t->my - cy, d = hypotf(dx, dy), a = atan2f(dy, dx);
            while (a < at) a += 2 * M_PI;
            if (d <= rad && d >= in && a >= at && a < e)
                found(t, R(t->mx, t->my, 0, 0), name, sfmt("%s   %.1f %%", exact(v[i]), v[i] / all * 100));
            at = e;
            continue;
        }
        p_begin(l->c);
        if (in) {
            p_move(cx + in * cosf(at), cy + in * sinf(at));
            p_line(cx + rad * cosf(at), cy + rad * sinf(at));
            p_arc(cx, cy, rad, rad, at, e);
            p_line(cx + in * cosf(e), cy + in * sinf(e));
            p_arc(cx, cy, in, in, e, at);
        } else {
            p_move(cx, cy);
            p_line(cx + rad * cosf(at), cy + rad * sinf(at));
            p_arc(cx, cy, rad, rad, at, e);
        }
        p_close();
        p_fill(hue(l, i));
        at = e;
    }
    if (t->on) return;
    at = -M_PI / 2;
    if (n > 1)
        for (int i = 0; i < n; i++) {
            line(l->c, cx + in * cosf(at), cy + in * sinf(at), cx + (rad + l->z) * cosf(at),
                cy + (rad + l->z) * sinf(at), 2 * l->z * 0.75f, l->paper);
            at += v[i] / all * 2 * M_PI;
        }
    at = -M_PI / 2;
    for (int i = 0; i < n; i++) {
        float w = v[i] / all * 2 * M_PI, m = at + w / 2, d = in ? (rad + in) / 2 : rad * 0.66f;
        const char *s = sfmt("%.0f%%", v[i] / all * 100);
        float tw = text_w(F_MED, l->fs, s);
        if (k->labels && w * d > tw + 6 * l->z && (!in || rad - in > tw + 3 * l->z))
            text_in(l->c, center(R(cx + d * cosf(m), cy + d * sinf(m), 0, 0), tw + 4, l->fs * 1.5f), A_CENTER, F_MED,
                l->fs, s, on_color(hue(l, i)));
        at += w;
    }
    if (!k->legend) return;
    float lh = l->fs * 1.7f;
    int cols = side ? 1 : 2;
    if (side) { lg.y += MAX(0, (lg.h - lh * n) / 2); }
    for (int i = 0; i < n; i++) {
        struct rect q = R(lg.x + i % cols * lg.w / cols, lg.y + i / cols * lh, lg.w / cols, lh);
        if (q.y + lh > r.y + r.h + 1) break;
        round_fill(l->c, R(q.x, q.y + (lh - 7 * l->z) / 2, 7 * l->z, 7 * l->z), 2 * l->z, hue(l, i));
        text_in(l->c, R(q.x + 11 * l->z, q.y, q.w - 13 * l->z, lh), A_LEFT, F_REG, l->fs,
            id[i] < 0 ? "Other" : D.cat[id[i]], l->ink);
    }
}

static void axis_chart(const struct look *l, const struct chart *k, struct rect r, struct tipq *t) {
    struct canvas *c = l->c;
    int ns = D.ns, np = D.np, kind = k->kind;
    float z = l->z, fs = l->fs;
    bool scat = kind == CH_SCATTER, bars = kind == CH_COLUMN || kind == CH_BAR, flat = kind == CH_BAR,
         stack = k->stacked && (bars || kind == CH_AREA) && ns > 1;
    u32 lined = (bars && !flat) || kind == CH_AREA ? k->lined : 0;  // these series are lines
    double lo = 0, hi = 0, xl = INFINITY, xh = -INFINITY;
    bool any = false;
    double lo2 = INFINITY, hi2 = -INFINITY;
#define AT(s, p) D.v[(s) * np + (p)]
    for (int p = 0; p < np; p++) {
        double up = 0, dn = 0;
        for (int s = 0; s < ns; s++) {
            double v = AT(s, p), x = !scat ? 0 : D.x ? D.x[s * np + p] : p + 1;
            if (isnan(v) || isnan(x)) continue;
            any = true;
            if (scat) {
                xl = MIN(xl, x);
                xh = MAX(xh, x);
            }
            if (stack && !(lined >> s & 1)) {
                if (v > 0) up += v;
                else dn += v;
            } else {
                lo2 = MIN(lo2, v);
                hi2 = MAX(hi2, v);
            }
        }
        if (stack) {
            lo2 = MIN(lo2, dn);
            hi2 = MAX(hi2, up);
        }
    }
    if (!any || (scat && !(xl <= xh))) {
        nothing(l, r, "There are no numbers in this range.");
        return;
    }
    lo = MIN(0, lo2);
    hi = MAX(0, hi2);
    if ((kind == CH_LINE || scat) && lo2 > 0 && hi2 - lo2 < hi2 * 0.35) {
        lo = lo2 - (hi2 - lo2) * 0.15;
        if (lo < 0) lo = 0;
    }
    if (hi == lo) hi = lo + 1;
    if (*k->yt) {
        struct rect q = cut_top(&r, fs * 1.6f);
        if (c) text_in(c, q, A_LEFT, F_REG, fs, k->yt, l->dim);
    }
    if (*k->xt) {
        struct rect q = cut_bottom(&r, fs * 1.6f);
        if (c) text_in(c, q, A_CENTER, F_REG, fs, k->xt, l->dim);
    }
    float lab = fs * 1.75f;
    int want = MAX(2, (int)((flat ? r.w * 0.75f : r.h - lab) / (flat ? 70 * z : 34 * z)));
    double step = round_step(hi - lo, want);
    if (*D.fmt && fmt_date(D.fmt)) step = MAX(1, step);
    lo = floor(lo / step + 1e-9) * step;
    hi = ceil(hi / step - 1e-9) * step;
    double top = MAX(fabs(lo), fabs(hi));
    float side = 0;
    struct rect pl = r;
    if (flat) {
        for (int p = 0; p < np; p++) side = MAX(side, text_w(F_REG, fs, D.cat[p]));
        side = MIN(side, r.w * 0.32f) + 7 * z;
        cut_bottom(&pl, lab);
        cut_left(&pl, side);
        cut_right(&pl, k->labels ? 26 * z : 12 * z);
    } else {
        for (double v = lo; v <= hi + step / 2; v += step) side = MAX(side, text_w(F_REG, fs, tick(v, top, step)));
        side += 6 * z;
        cut_left(&pl, side);
        cut_bottom(&pl, lab);
        cut_top(&pl, k->labels ? fs * 1.5f : fs * 0.6f);
        cut_right(&pl, 5 * z);
    }
    if (pl.w < 10 || pl.h < 10) return;
#define VY(v) \
    (flat ? pl.x + (float)(((v) - lo) / (hi - lo)) * pl.w : pl.y + pl.h - (float)(((v) - lo) / (hi - lo)) * pl.h)
    if (c)
        for (double v = lo; v <= hi + step / 2; v += step) {
            double q = fabs(v) < step / 1e6 ? 0 : v;
            float a = VY(q);
            bool base = q == 0;
            color lc = base ? mix(l->line, l->dim, 0.6f) : l->line;
            float w = MAX(0.75f * z, 1 / c->s);
            if (flat) {
                fill(c, R(a - w / 2, pl.y, w, pl.h), lc);
                text_in(c, R(a - 40 * z, pl.y + pl.h + 2 * z, 80 * z, lab), A_CENTER, F_REG, fs, tick(q, top, step),
                    l->dim);
            } else {
                fill(c, R(pl.x, a - w / 2, pl.w, w), lc);
                text_in(c, R(r.x, a - fs, side - 6 * z, 2 * fs), A_RIGHT, F_REG, fs, tick(q, top, step), l->dim);
            }
        }
    if (scat) {
        double xs = round_step(xh - xl, MAX(2, (int)(pl.w / (60 * z))));
        if (xh == xl) {
            xl -= 1;
            xh += 1;
            xs = 1;
        }
        xl = floor(xl / xs + 1e-9) * xs;
        xh = ceil(xh / xs - 1e-9) * xs;
        char keep[64];
        snprintf(keep, sizeof(keep), "%s", D.fmt);
        *D.fmt = 0;
        if (c)
            for (double v = xl; v <= xh + xs / 2; v += xs) {
                float a = pl.x + (v - xl) / (xh - xl) * pl.w;
                text_in(c, R(a - 40 * z, pl.y + pl.h + 2 * z, 80 * z, lab), A_CENTER, F_REG, fs,
                    tick(fabs(v) < xs / 1e6 ? 0 : v, MAX(fabs(xl), fabs(xh)), xs), l->dim);
            }
        snprintf(D.fmt, sizeof(D.fmt), "%s", keep);
        float best = 14 * z;
        for (int s = 0; s < ns; s++)
            for (int p = 0; p < np; p++) {
                double x = D.x ? D.x[s * np + p] : p + 1, y = AT(s, p);
                if (isnan(x) || isnan(y)) continue;
                float a = pl.x + (x - xl) / (xh - xl) * pl.w, e = VY(y);
                if (t->on) {
                    float d = hypotf(a - t->mx, e - t->my);
                    if (d < best) {
                        best = d;
                        found(t, center(R(a, e, 0, 0), 8 * z, 8 * z), ns > 1 ? D.name[s] : "",
                            sfmt("%s, %s", num_str(x), exact(y)));
                    }
                    continue;
                }
                disc(c, a, e, 4.2f * z, l->paper);
                disc(c, a, e, 3.2f * z, hue(l, s));
            }
        return;
    }
    float slot = (flat ? pl.h : pl.w) / np, first = flat ? pl.y : pl.x;
    if (kind == CH_AREA && np > 1) {
        slot = pl.w / (np - 1);
        first = pl.x - slot / 2;
    }
    if (c) {
        float need = 0;
        if (!flat) {
            for (int p = 0; p < np; p++) need = MAX(need, text_w(F_REG, fs, D.cat[p]));
            need = MIN(need, 90 * z) + 8 * z;
        } else need = fs * 1.35f;
        int every = MAX(1, (int)ceilf(need / slot - 0.02f));
        if (every > 1 && !flat && need > 60 * z && slot > 34 * z) every = 1;
        for (int p = 0; p < np; p += every) {
            float m = first + (p + 0.5f) * slot;
            if (flat) text_in(c, R(r.x, m - fs, side - 7 * z, 2 * fs), A_RIGHT, F_REG, fs, D.cat[p], l->dim);
            else {
                float w = MAX(slot * every - 4 * z, 10 * z), a = m - w / 2;
                if (kind == CH_AREA) a = clampf(a, r.x, r.x + r.w - w);
                text_in(c, R(a, pl.y + pl.h + 2 * z, w, lab), A_CENTER, F_REG, fs, D.cat[p], l->dim);
            }
        }
    }
    if (t->on && !bars) {  // lines: all values at the nearest place
        if (!inside(inset(pl, -6 * z), t->mx, t->my)) return;
        int p = CLAMP((int)((t->mx - first) / slot), 0, np - 1);
        struct str o = { 0 };
        float y0 = pl.y;
        for (int s = 0; s < ns && s < 9; s++)
            if (!isnan(AT(s, p))) {
                if (ns > 1) putf(&o, "%s%s: %s", o.n ? "\n" : "", D.name[s], exact(AT(s, p)));
                else put(&o, exact(AT(s, p)), -1);
            }
        if (o.n) found(t, R(first + (p + 0.5f) * slot, y0, 0, pl.h), D.cat[p], o.b);
        free(o.b);
        return;
    }
    if (bars) {
        int own = 0, nth_[MAXS];
        for (int s = 0; s < ns; s++) nth_[s] = lined >> s & 1 ? 0 : own++;
        int groups = stack || !own ? 1 : own;
        float gap = 1.5f * z, bw = MIN((slot * 0.78f - gap * (groups - 1)) / groups, 24 * z * (t->wide ? 1.7f : 0.9f));
        if (bw < 1) {
            bw = MAX(slot * 0.8f / groups, 0.3f);
            gap = 0;
        }
        float all = bw * groups + gap * (groups - 1);
        for (int p = 0; p < np; p++) {
            double up = 0, dn = 0;
            float at = first + (p + 0.5f) * slot - all / 2;
            int lastup = -1, lastdn = -1;
            if (stack)
                for (int s = 0; s < ns; s++) {
                    double v = AT(s, p);
                    if (lined >> s & 1) continue;
                    if (v > 0) lastup = s;
                    if (v < 0) lastdn = s;
                }
            for (int s = 0; s < ns; s++) {
                double v = AT(s, p);
                if (isnan(v)) continue;
                if (lined >> s & 1) {
                    float x = first + (p + 0.5f) * slot, y = VY(v);
                    if (t->on && hypotf(t->mx - x, t->my - y) < 9 * z)
                        found(t, center(R(x, y, 0, 0), 8 * z, 8 * z), sfmt("%s, %s", D.cat[p], D.name[s]), exact(v));
                    continue;
                }
                double from = 0, to = v;
                if (stack) {
                    from = v >= 0 ? up : dn;
                    to = from + v;
                    if (v >= 0) up = to;
                    else dn = to;
                }
                float a = VY(from), e = VY(to), o = at + (stack ? 0 : nth_[s] * (bw + gap));
                struct rect q = flat ? R(MIN(a, e), o, fabsf(e - a), bw) : R(o, MIN(a, e), bw, fabsf(e - a));
                bool tip = !stack || s == (v >= 0 ? lastup : lastdn);
                if (stack && !tip) {
                    float g = MIN(gap, (flat ? q.w : q.h) / 2);
                    if (flat) {
                        q.w -= g;
                        if (v < 0) q.x += g;
                    } else {
                        q.h -= g;
                        if (v >= 0) q.y += g;
                    }
                }
                if (t->on) {
                    struct rect h = flat ? R(pl.x, q.y - 1, MAX(q.x + q.w - pl.x, 12 * z), q.h + 2)
                                         : R(q.x - 1, stack ? q.y : MIN(q.y, pl.y + pl.h - 12 * z), q.w + 2,
                                               stack ? q.h : MAX(q.h, 12 * z));
                    if (stack) h = inset(q, -1);
                    if (inside(h, t->mx, t->my))
                        found(t, q, ns > 1 ? sfmt("%s, %s", D.cat[p], D.name[s]) : D.cat[p], exact(v));
                    continue;
                }
                bar_path(c, q, tip ? 3 * z : 0,
                    flat         ? (v >= 0 ? 1 : 3)
                        : v >= 0 ? 0
                                 : 2,
                    ns == 1 && !stack ? hue(l, 0) : hue(l, s));
                if (!k->labels) continue;
                const char *x = exact(v);
                float tw = text_w(F_REG, fs, x);
                if (stack) {
                    if ((flat ? q.w : q.h) > (flat ? tw + 8 * z : fs * 1.5f) &&
                        (flat ? q.h > fs * 1.2f : q.w > tw + 4 * z))
                        text_in(c, q, A_CENTER, F_REG, fs, x, on_color(hue(l, s)));
                } else if (flat) {
                    if (bw + gap >= fs * 1.05f)
                        text(c, F_REG, fs, v >= 0 ? q.x + q.w + 4 * z : q.x - tw - 4 * z,
                            q.y + (q.h - line_h(F_REG, fs)) / 2, x, l->ink);
                } else if (tw < (groups > 1 ? bw + gap : slot) + 2 * z)
                    text(c, F_REG, fs, q.x + (q.w - tw) / 2,
                        v >= 0 ? q.y - line_h(F_REG, fs) - 1.5f * z : q.y + q.h + 1.5f * z, x, l->ink);
            }
        }
        if (!lined || t->on) return;
    }
    double *base = calloc(np, sizeof(double));
    for (int s = 0; s < ns; s++) {
        bool plain = lined >> s & 1, on = stack && !plain;
        if (bars && !plain) continue;
        const double *raw = &AT(s, 0);
        double *v = malloc(np * sizeof(*v));
        for (int p = 0; p < np; p++) v[p] = on ? base[p] + (isnan(raw[p]) ? 0 : raw[p]) : raw[p];
        color col = hue(l, s);
#define PX(p) (first + ((p) + 0.5f) * slot)
#define TO(p)                                                                                 \
    do {                                                                                      \
        if (k->smooth && !isnan(v[(p) - 1])) {                                                \
            float d = slot / 3;                                                               \
            p_cubic(PX((p) - 1) + d, VY(v[(p) - 1] + curve_y(v, np, (p) - 1) / 3), PX(p) - d, \
                VY(v[p] - curve_y(v, np, p) / 3), PX(p), VY(v[p]));                           \
        } else p_line(PX(p), VY(v[p]));                                                       \
    } while (0)
        for (int p = 0; p < np;) {
            while (p < np && isnan(v[p])) p++;
            int a = p;
            while (p < np && !isnan(v[p])) p++;
            if (a == p) break;
            if (kind == CH_AREA && !plain && p - a > 1) {
                p_begin(c);
                p_move(PX(a), VY(v[a]));
                for (int i = a + 1; i < p; i++) TO(i);
                if (on)
                    for (int i = p - 1; i >= a; i--) p_line(PX(i), VY(base[i]));
                else {
                    p_line(PX(p - 1), VY(MAX(lo, MIN(hi, 0))));
                    p_line(PX(a), VY(MAX(lo, MIN(hi, 0))));
                }
                p_close();
                p_fill(alpha(col, on ? 0.45f : 0.12f));
            }
            if (p - a > 1) {
                p_begin(c);
                p_move(PX(a), VY(v[a]));
                for (int i = a + 1; i < p; i++) TO(i);
                p_stroke(1.5f * z, col);
            }
            if (np <= 14 || p - a == 1)
                for (int i = a; i < p; i++) {
                    if (kind == CH_AREA && !plain && p - a > 1) break;
                    disc(c, PX(i), VY(v[i]), 4.4f * z, l->paper);
                    disc(c, PX(i), VY(v[i]), 3 * z, col);
                }
        }
        if (k->labels) {
            int step_ = ns == 1 ? MAX(1, (int)ceilf(46 * z / slot)) : np;
            for (int p = ns == 1 ? 0 : np - 1; p < np; p += step_)
                if (!isnan(raw[p])) {
                    const char *x = exact(raw[p]);
                    float tw = text_w(F_REG, fs, x), a = clampf(PX(p) - tw / 2, r.x, r.x + r.w - tw);
                    text(c, F_REG, fs, a, VY(v[p]) - line_h(F_REG, fs) - 5 * z, x, l->ink);
                }
        }
        if (on) memcpy(base, v, np * sizeof(*v));
        free(v);
    }
    free(base);
}

static void whole(struct canvas *c, struct book *b, const struct chart *k, struct rect r, float z, color paper,
    color ink, struct tipq *t) {
    struct look l = { .c = c,
        .z = z,
        .fs = 8.5f * z,
        .ink = ink,
        .dim = mix(paper, ink, 0.66f),
        .line = mix(paper, ink, 0.11f),
        .paper = paper,
        .pal = k->own[0] ? k->own : chart_colors[CLAMP(k->palette, 0, NPALETTE - 1)] };
    struct box o = { 0 };
    if (c) o = clip_to(c, r);
    r = inset2(r, 11 * z, 9 * z);
    if (*k->title) {
        struct rect q = cut_top(&r, 19 * z);
        if (c) text_in(c, q, A_LEFT, F_BOLD, 11 * z, k->title, l.ink);
    }
    bool ok = collect(b, k);
    if (!ok) {
        nothing(&l, r, k->sh < 0 ? "The table of this chart is gone." : "There are no numbers in this range.");
        goto done;
    }
    bool rounds = k->kind == CH_PIE || k->kind == CH_DONUT;
    int n = D.ns;
    if (k->legend && !rounds && n > 1) {
        float x = r.x, y = r.y, lh = l.fs * 1.7f;
        for (int i = 0; i < n; i++) {
            float w = MIN(text_w(F_REG, l.fs, D.name[i]) + 23 * z, r.w);
            if (x + w > r.x + r.w + 12 * z && x > r.x) {
                x = r.x;
                y += lh;
                if (y - r.y > lh * 2.5f) break;
            }
            if (c) {
                if (k->kind == CH_LINE || k->kind == CH_AREA || (k->kind == CH_COLUMN && k->lined >> i & 1))
                    round_fill(c, R(x, y + lh / 2 - z, 10 * z, 2 * z), z, hue(&l, i));
                else round_fill(c, R(x, y + (lh - 7 * z) / 2, 7 * z, 7 * z), 2 * z, hue(&l, i));
                text_in(c, R(x + 13 * z, y, w - 20 * z, lh), A_LEFT, F_REG, l.fs, D.name[i], l.ink);
            }
            x += w;
        }
        cut_top(&r, y + lh + 3 * z - r.y);
    }
    if (r.w > 20 && r.h > 20) {
        if (rounds) round_chart(&l, k, r, t);
        else axis_chart(&l, k, r, t);
    }

done:
    if (c) c->clip = o;
}

void chart_draw_on(
    struct canvas *c, struct book *b, const struct chart *k, struct rect r, float z, color paper, color ink) {
    struct tipq t = { .wide = true };
    whole(c, b, k, r, z, paper, ink, &t);
}

void chart_draw(struct canvas *c, struct book *b, const struct chart *k, struct rect r, float z, bool dark) {
    struct tipq t = { 0 };
    whole(c, b, k, r, z, dark ? RGB(0x191919) : RGB(0xFFFFFF), dark ? RGB(0xEFEFEF) : RGB(0x191919), &t);
}

bool chart_tip(struct book *b, const struct chart *k, struct rect r, float z, float mx, float my, char *o, int size,
    struct rect *mark) {
    struct tipq t = { .on = true, .mx = mx, .my = my, .o = o, .size = size, .mark = mark };
    whole(NULL, b, k, r, z, RGB(0xFFFFFF), RGB(0), &t);
    return t.hit;
}
