// SPDX-License-Identifier: GPL-3.0-or-later
// Formulas: words, a tree, and the value of the tree. See sheet.h for how results are kept.
#include "sheet.h"
#include <setjmp.h>

enum { N_NUM, N_STR, N_BOOL, N_ERR, N_REF, N_NAME, N_CALL, N_ARR, N_NONE, N_NEG, N_PLUS, N_PCT, N_SPAN, N_BIN };

// a: the first child, next: its neighbour (0 = none); s: place in the pool + 1
struct fnode {
    u8 op, k;
    u16 fn;
    int a, next;
    union {
        double n;
        struct {
            int s;
            struct area g;
        };
    };
};

enum { DEEP = 48, NODES = 3000, MAXSRC = 8192 };

static struct {
    struct book *b;
    struct formula *f;
    int sh, r, c, arr, depth, nodes, names;
    struct formula *busy[DEEP + 1];
    struct {
        int sh, r, c;
    } want;
    jmp_buf jmp;
} K;

static const char *const ERR[] = { "", "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#CIRC!" };
const char *err_name(int e) { return ERR[CLAMP(e, 0, E_CIRC)]; }

// ---- memory for one computation -----------------------------------------------------------------
static struct blk {
    struct blk *prev;
    size_t n, cap;
    char b[] __attribute__((aligned(16)));
} *top;

struct tmark {
    struct blk *k;
    size_t n;
};

static void *tmp(size_t n) {
    n = (n + 15) & ~15ull;
    if (!top || top->n + n > top->cap) {
        size_t cap = MAX(n, 32768 - sizeof(struct blk));
        struct blk *k = malloc(sizeof(*k) + cap);
        k->prev = top;
        k->n = 0;
        k->cap = cap;
        top = k;
    }
    void *p = top->b + top->n;
    top->n += n;
    return p;
}

static struct tmark mark(void) { return (struct tmark){ top, top ? top->n : 0 }; }

static void release(struct tmark m) {
    while (top && top != m.k) {
        if (!m.k && !top->prev && top->cap <= 32768) {
            top->n = 0;
            return;
        }
        struct blk *k = top->prev;
        free(top);
        top = k;
    }
    if (top) top->n = m.n;
}

static struct val num(double d) {
    struct val v = { .t = V_NUM };
    v.n = d;
    if (!isfinite(d)) {
        v.t = V_ERR;
        v.n = E_NUM;
    }
    return v;
}

static struct val er(int e) {
    struct val v = { .t = V_ERR };
    v.n = e;
    return v;
}

static struct val yes(bool b) {
    struct val v = { .t = V_BOOL };
    v.n = b;
    return v;
}

static struct val txt(const char *s) {
    struct val v = { .t = V_TEXT };
    v.n = 0;
    v.s = s;
    return v;
}

static struct val txtn(const char *s, int n) {
    char *o = tmp(n + 1);
    memcpy(o, s, n);
    o[n] = 0;
    return txt(o);
}

static struct val taken(struct str *o) {
    struct val v = o->n > 1 << 20 ? er(E_VALUE) : txtn(o->b ? o->b : "", o->n);
    free(o->b);
    return v;
}

static const struct val NONE;

struct sstr *ss_new(const char *s, int n) {
    if (n < 0) n = strlen(s);
    struct sstr *t = malloc(sizeof(*t) + n + 1);
    t->ref = 1;
    t->n = n;
    memcpy(t->s, s, n);
    t->s[n] = 0;
    return t;
}

void ss_free(struct sstr *s) {
    if (s && !--s->ref) free(s);
}

struct formula *fm_new(const char *src) {
    while (*src == ' ') src++;
    int n = strlen(src);
    while (n && src[n - 1] == ' ') n--;
    struct formula *f = calloc(1, sizeof(*f) + n + 1);
    f->ref = 1;
    f->root = -1;
    memcpy(f->src, src, n);
    return f;
}

void fm_free(struct formula *f) {
    if (f && !--f->ref) {
        ss_free(f->s);
        free(f->ast);
        free(f->pool);
        free(f);
    }
}

// ---- letters and comparing ----------------------------------------------------------------------
u32 lower_cp(u32 c) {
    if (c < 128) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F))
        return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x4BF)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c + 1 : c;
    return c;
}

u32 upper_cp(u32 c) {
    if (c < 128) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (c == 0xFF) return 0x178;
    if ((c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) || (c >= 0x430 && c <= 0x44F))
        return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x4BF)) return c & ~1u;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c : c - 1;
    return c;
}

int cmp_text(const char *a, const char *b) {
    for (;;) {
        u32 x, y;
        int i = utf8_get(a, &x), j = utf8_get(b, &y);
        if (!i || !j) return !i && !j ? 0 : i ? 1 : -1;
        x = lower_cp(x);
        y = lower_cp(y);
        if (x != y) return x < y ? -1 : 1;
        a += i;
        b += j;
    }
}

static int starts(const char *s, const char *q) {
    const char *p = s;
    while (*q) {
        u32 x, y;
        int i = utf8_get(p, &x), j = utf8_get(q, &y);
        if (!i || lower_cp(x) != lower_cp(y)) return -1;
        p += i;
        q += j;
    }
    return p - s;
}

bool has_text(const char *s, const char *q) {
    if (!*q) return true;
    for (;; s++) {
        if (starts(s, q) >= 0) return true;
        if (!*s) return false;
    }
}

// 0.1 + 0.2 = 0.3
static int same_num(double a, double b) {
    if (a == b) return 0;
    double d = a - b;
    if (fabs(d) <= 4e-15 * MAX(fabs(a), fabs(b))) return 0;
    return d < 0 ? -1 : 1;
}

static int rank_of(const struct val *v) {
    return v->t == V_NUM ? 1 : v->t == V_TEXT ? 2 : v->t == V_BOOL ? 3 : v->t == V_ERR ? 4 : 5;
}

int cmp_vals(const struct val *a, const struct val *b) {
    int x = rank_of(a), y = rank_of(b);
    if (x != y) return x < y ? -1 : 1;
    return x == 2 ? cmp_text(a->s, b->s) : x == 5 ? 0 : same_num(a->n, b->n);
}

// ---- references ---------------------------------------------------------------------------------
int col_name(char *o, int c) {
    char b[8];
    int n = 0;
    for (c++; c > 0; c = (c - 1) / 26) b[n++] = 'A' + (c - 1) % 26;
    for (int i = 0; i < n; i++) o[i] = b[n - 1 - i];
    o[n] = 0;
    return n;
}

static bool name_ch(u8 c) { return isalnum(c) || c == '_' || c == '.' || c >= 0x80; }

static int letters(const char *s, int *c) {
    int n = 0, v = 0;
    while (isalpha((u8)s[n]) && n < 4) v = v * 26 + toupper((u8)s[n++]) - 'A' + 1;
    if (!n || n > 3 || v > MAXCOL) return 0;
    *c = v - 1;
    return n;
}

static int digits(const char *s, int *r) {
    int n = 0;
    long v = 0;
    while (isdigit((u8)s[n]) && n < 9) v = v * 10 + s[n++] - '0';
    if (!n || v < 1 || v > MAXROW) return 0;
    *r = v - 1;
    return n;
}

static int one_ref(const char *s, int *r, int *c, int *abs, int *kind) {  // kind: 0 cell, 1 only a column, 2 only a row
    int i = 0, n;
    bool d = s[0] == '$';
    i += d;
    *abs = 0;
    if ((n = letters(s + i, c))) {
        if (d) *abs |= 2;
        i += n;
        bool e = s[i] == '$';
        if ((n = digits(s + i + e, r))) {
            if (e) *abs |= 1;
            *kind = 0;
            return i + e + n;
        }
        if (e) return 0;
        *kind = 1;
        return i;
    }
    if ((n = digits(s + i, r))) {
        if (d) *abs |= 1;
        *kind = 2;
        return i + n;
    }
    return 0;
}

static int ref_at(const char *s, struct tok *t) {  // length of a reference at s, 0 = none
    int r, c, a, k, r2, c2, a2, k2, n = one_ref(s, &r, &c, &a, &k), m;
    if (!n) return 0;
    struct area g;
    bool range = false;
    u8 abs = a;
    if (s[n] == ':' && (m = one_ref(s + n + 1, &r2, &c2, &a2, &k2)) && k2 == k && !name_ch(s[n + 1 + m]) &&
        s[n + 1 + m] != '(' && s[n + 1 + m] != '!') {
        n += 1 + m;
        range = true;
        abs |= a2 << 2;
        if (k == 1) {
            r = 0;
            r2 = MAXROW - 1;
            abs |= 5;
        }
        if (k == 2) {
            c = 0;
            c2 = MAXCOL - 1;
            abs |= 10;
        }
    } else {
        if (k) return 0;
        r2 = r;
        c2 = c;
        abs |= a << 2;
    }
    if (name_ch(s[n]) || s[n] == '(' || s[n] == '!') return 0;
    if (r > r2) {
        int q = r;
        r = r2;
        r2 = q;
        abs = (abs & ~5) | (abs & 1) << 2 | (abs >> 2 & 1);
    }
    if (c > c2) {
        int q = c;
        c = c2;
        c2 = q;
        abs = (abs & ~10) | (abs & 2) << 2 | (abs >> 2 & 2);
    }
    g = (struct area){ r, c, r2, c2 };
    t->g = g;
    t->abs = abs;
    t->range = range;
    return n;
}

bool area_parse(const char *s, struct area *g) {
    struct tok t = { 0 };
    int n = ref_at(s, &t);
    if (!n || s[n]) return false;
    *g = t.g;
    return true;
}

static void put_area(struct str *o, struct area g, u8 abs, bool range) {
    char a[8], b[8];
    col_name(a, g.c0);
    col_name(b, g.c1);
    const char *d[4];
    for (int i = 0; i < 4; i++) d[i] = abs >> i & 1 ? "$" : "";
    if (range && g.r0 == 0 && g.r1 == MAXROW - 1) putf(o, "%s%s:%s%s", d[1], a, d[3], b);
    else if (range && g.c0 == 0 && g.c1 == MAXCOL - 1) putf(o, "%s%d:%s%d", d[0], g.r0 + 1, d[2], g.r1 + 1);
    else {
        putf(o, "%s%s%s%d", d[1], a, d[0], g.r0 + 1);
        if (range) putf(o, ":%s%s%s%d", d[3], b, d[2], g.r1 + 1);
    }
}

const char *area_name(struct area g) {
    static char b[8][48];
    static int k;
    struct str o = { 0 };
    put_area(&o, g, 0, g.r0 != g.r1 || g.c0 != g.c1);
    char *q = b[k = (k + 1) & 7];
    snprintf(q, 48, "%s", o.b);
    free(o.b);
    return q;
}

void put_sheet(struct str *o, const char *n) {
    bool q = !*n || isdigit((u8)*n);
    int r, c, a, k;
    for (const char *p = n; *p; p++)
        if (!name_ch(*p)) q = true;
    int l = one_ref(n, &r, &c, &a, &k);
    if (l && !n[l] && !k) q = true;
    if (!q) {
        put(o, n, -1);
        put(o, "!", 1);
        return;
    }
    put(o, "'", 1);
    for (const char *p = n; *p; p++) {
        put(o, p, 1);
        if (*p == '\'') put(o, "'", 1);
    }
    put(o, "'!", 2);
}

int fm_tok(const char *s, int i, struct tok *t) {
    memset(t, 0, sizeof(*t));
    while (s[i] == ' ' || s[i] == '\n' || s[i] == '\t' || s[i] == '\r') i++;
    t->a = i;
    u8 c = s[i];
    int n;
    if (!c) {
        t->b = i;
        return i;
    }
#define DONE(kind, end) \
    do {                \
        t->t = (kind);  \
        t->b = (end);   \
        return t->b;    \
    } while (0)
    if (c == '"') {
        for (i++; s[i]; i++)
            if (s[i] == '"') {
                if (s[i + 1] == '"') i++;
                else DONE(TK_STR, i + 1);
            }
        DONE(TK_BAD, i);
    }
    if (c == '#') {
        for (int e = E_CIRC; e >= 1; e--)
            if (!strncasecmp(s + i, ERR[e], strlen(ERR[e]))) {
                t->n = e;
                DONE(TK_ERR, i + (int)strlen(ERR[e]));
            }
        DONE(TK_BAD, i + 1);
    }
    if ((n = ref_at(s + i, t))) DONE(TK_REF, i + n);
    if (isdigit(c) || (c == '.' && isdigit((u8)s[i + 1]))) {
        int j = i;
        while (isdigit((u8)s[j])) j++;
        if (s[j] == '.') {
            j++;
            while (isdigit((u8)s[j])) j++;
        }
        if ((s[j] == 'e' || s[j] == 'E') && isdigit((u8)s[j + 1 + (s[j + 1] == '+' || s[j + 1] == '-')])) {
            j += 2;
            while (isdigit((u8)s[j])) j++;
        }
        char b[64];
        snprintf(b, sizeof(b), "%.*s", MIN(j - i, 63), s + i);
        t->n = strtod(b, NULL);
        if (name_ch(s[j]) && s[j] != '.') {
            while (name_ch(s[j])) j++;
            DONE(TK_NAME, j);
        }
        DONE(TK_NUM, j);
    }
    if (c == '\'' || name_ch(c)) {
        int j = i;
        if (c == '\'') {
            for (j++; s[j] && !(s[j] == '\'' && s[j + 1] != '\''); j++)
                if (s[j] == '\'') j++;
            if (!s[j] || s[j + 1] != '!') DONE(TK_BAD, s[j] ? j + 1 : j);
            t->sha = i;
            j++;
            t->shn = j - i;
        } else {
            while (name_ch(s[j])) j++;
            if (s[j] == '!') {
                t->sha = i;
                t->shn = j - i;
            }
        }
        if (t->shn) {
            j++;
            if ((n = ref_at(s + j, t))) DONE(TK_REF, j + n);
            if (!strncasecmp(s + j, "#REF!", 5)) {
                t->n = E_REF;
                DONE(TK_ERR, j + 5);
            }
            DONE(TK_BAD, j);
        }
        int k = j;
        while (s[k] == ' ') k++;
        DONE(s[k] == '(' ? TK_FUNC : TK_NAME, j);
    }
    static const char TWO[][3] = { "<=", ">=", "<>" };
    for (int k = 0; k < 3; k++)
        if (!strncmp(s + i, TWO[k], 2)) {
            t->op = "lgn"[k];
            DONE(TK_OP, i + 2);
        }
    t->op = c;
    DONE(strchr("+-*/^&=<>%(),;{}:", c) ? TK_OP : TK_BAD, i + 1);
#undef DONE
}

static bool sheet_is(const char *s, int n, const char *name) {  // the word before "!" means this table
    char b[140];
    int k = 0;
    if (n && *s == '\'') {
        for (int i = 1; i < n - 1 && k < 138; i++) {
            b[k++] = s[i];
            if (s[i] == '\'') i++;
        }
    } else
        for (int i = 0; i < n && k < 138; i++) b[k++] = s[i];
    b[k] = 0;
    return !cmp_text(b, name);
}

bool span_shift(int *a, int *b, int at, int n, int lim) {
    if (n > 0) {
        if (*a >= at) *a += n;
        if (*b >= at) *b += n;
        *b = MIN(*b, lim - 1);
        return *a < lim;
    }
    int e = at - n;
    if (*a >= at && *b < e) return false;
    if (*a >= e) *a += n;
    else if (*a >= at) *a = at;
    if (*b >= e) *b += n;
    else if (*b >= at) *b = at - 1;
    return true;
}

char *fm_shift(const char *src, const struct shift *s) {
    struct str o = { 0 };
    int at = 0, done = 0;
    bool any = false;
    struct tok t;
    for (;;) {
        at = fm_tok(src, at, &t);
        if (t.t == TK_END) break;
        if (t.t != TK_REF && !(t.shn && s->kind == SH_NAME)) continue;
        bool mine = t.shn ? s->sheet && sheet_is(src + t.sha, t.shn, s->sheet) : s->here;
        struct area g = t.g, was = g;
        bool gone = false, name = false;
        const char *to = NULL;
        if (s->kind == SH_COPY) {
            bool cols = t.range && g.r0 == 0 && g.r1 == MAXROW - 1, rows = t.range && g.c0 == 0 && g.c1 == MAXCOL - 1;
            if (!cols) {
                if (!(t.abs & 1)) g.r0 += s->dr;
                if (!(t.abs & 4)) g.r1 += s->dr;
            }
            if (!rows) {
                if (!(t.abs & 2)) g.c0 += s->dc;
                if (!(t.abs & 8)) g.c1 += s->dc;
            }
            gone = MIN(g.r0, g.r1) < 0 || MIN(g.c0, g.c1) < 0 || MAX(g.r0, g.r1) >= MAXROW || MAX(g.c0, g.c1) >= MAXCOL;
            if (g.r0 > g.r1) {
                int q = g.r0;
                g.r0 = g.r1;
                g.r1 = q;
            }
            if (g.c0 > g.c1) {
                int q = g.c0;
                g.c0 = g.c1;
                g.c1 = q;
            }
        } else if (!mine) continue;
        else if (s->kind == SH_NAME) {
            name = true;
            to = s->to;
        } else if (s->kind == SH_MOVE) {
            if (g.r0 < s->g.r0 || g.r1 > s->g.r1 || g.c0 < s->g.c0 || g.c1 > s->g.c1) continue;
            g.r0 += s->dr;
            g.r1 += s->dr;
            g.c0 += s->dc;
            g.c1 += s->dc;
            if (s->to) {
                name = true;
                to = s->to;
            }
            gone = g.r0 < 0 || g.c0 < 0 || g.r1 >= MAXROW || g.c1 >= MAXCOL;
        } else {
            int *a = s->kind == SH_ROWS ? &g.r0 : &g.c0, *b = s->kind == SH_ROWS ? &g.r1 : &g.c1,
                lim = s->kind == SH_ROWS ? MAXROW : MAXCOL;
            if (*a == 0 && *b == lim - 1 && t.range) continue;
            gone = !span_shift(a, b, s->at, s->n, lim);
        }
        if (!gone && !name && !memcmp(&g, &was, sizeof(g))) continue;
        any = true;
        put(&o, src + done, t.a - done);
        done = t.b;
        if (gone) {
            put(&o, "#REF!", 5);
            continue;
        }
        if (name) put_sheet(&o, to);
        else if (t.shn) {
            put(&o, src + t.sha, t.shn);
            put(&o, "!", 1);
        }
        if (t.t == TK_REF) put_area(&o, g, t.abs, t.range);
        else put(&o, ERR[E_REF], -1);
    }
    if (!any) {
        free(o.b);
        return NULL;
    }
    put(&o, src + done, -1);
    return o.b;
}

// ---- the tree -----------------------------------------------------------------------------------
struct fdef {
    struct func f;
    struct val (*fn)(struct val *a, int n);
    struct val (*lazy)(const struct fnode *q);
};

static const struct fdef FN[];
static const int NFN;

struct comp {
    const char *s;
    struct tok t;
    int at, n, cap, deep;
    struct fnode *v;
    struct str pool;
    const char *err;
};

static void next(struct comp *k) {
    k->at = fm_tok(k->s, k->at, &k->t);
    if (k->t.t == TK_BAD && !k->err)
        k->err = k->s[k->t.a] == '"' ? "A text is not closed with a quote."
                                     : "There is a character that does not belong here.";
}

static int node(struct comp *k, int op) {
    if (k->n == k->cap) k->v = realloc(k->v, (k->cap = k->cap ? k->cap * 2 : 8) * sizeof(*k->v));
    memset(&k->v[k->n], 0, sizeof(*k->v));
    k->v[k->n].op = op;
    return k->n++;
}

static bool op_is(struct comp *k, int c) { return k->t.t == TK_OP && k->t.op == c; }
static int bin(struct comp *k, int lvl);

static int fail(struct comp *k, const char *why) {
    if (!k->err) k->err = why;
    return node(k, N_NONE);
}

static int keep_text(struct comp *k, const char *s, int n) {
    int at = k->pool.n + 1;
    put(&k->pool, s, n);
    put(&k->pool, "", 1);
    return at;
}

static int keep_sheet(struct comp *k) {
    if (!k->t.shn) return 0;
    const char *s = k->s + k->t.sha;
    int n = k->t.shn, at = k->pool.n + 1;
    if (*s == '\'') {
        for (int i = 1; i < n - 1; i++) {
            put(&k->pool, s + i, 1);
            if (s[i] == '\'') i++;
        }
    } else put(&k->pool, s, n);
    put(&k->pool, "", 1);
    return at;
}

static int func_num(const char *s, int n);

static int primary(struct comp *k) {
    struct tok t = k->t;
    int i;
    if (k->err) return node(k, N_NONE);
    switch (t.t) {
    case TK_NUM:
        i = node(k, N_NUM);
        k->v[i].n = t.n;
        next(k);
        return i;
    case TK_ERR:
        i = node(k, N_ERR);
        k->v[i].n = t.n;
        next(k);
        return i;
    case TK_STR: {
        i = node(k, N_STR);
        int at = k->pool.n + 1;
        for (int j = t.a + 1; j < t.b - 1; j++) {
            put(&k->pool, k->s + j, 1);
            if (k->s[j] == '"') j++;
        }
        put(&k->pool, "", 1);
        k->v[i].s = at;
        next(k);
        return i;
    }
    case TK_REF: {
        i = node(k, N_REF);
        int s = keep_sheet(k);
        k->v[i].s = s;
        k->v[i].g = t.g;
        next(k);
        return i;
    }
    case TK_NAME: {
        int n = t.b - t.a;
        const char *s = k->s + t.a;
        bool y = n == 4 && !strncasecmp(s, "true", 4);
        if (y || (n == 5 && !strncasecmp(s, "false", 5))) {
            i = node(k, N_BOOL);
            k->v[i].n = y;
        } else {
            i = node(k, N_NAME);
            int at = keep_text(k, s, n);
            k->v[i].s = at;
        }
        next(k);
        return i;
    }
    case TK_FUNC: {
        const char *s = k->s + t.a;
        int n = t.b - t.a, count = 0, last = 0;
        int f = func_num(s, n);
        i = node(k, N_CALL);
        k->v[i].fn = f < 0 ? 0xFFFF : f;
        next(k);
        next(k);
        if (op_is(k, ')')) {
            next(k);
            goto args;
        }
        for (;;) {
            int a;
            if (op_is(k, ',') || op_is(k, ';') || op_is(k, ')')) a = node(k, N_NONE);
            else a = bin(k, 0);
            if (k->err) return i;
            if (last) k->v[last].next = a;
            else k->v[i].a = a;
            last = a;
            count++;
            if (op_is(k, ',') || op_is(k, ';')) {
                next(k);
                continue;
            }
            if (op_is(k, ')')) {
                next(k);
                break;
            }
            return fail(k, k->t.t == TK_END ? "A bracket is not closed." : "An operator or a comma is missing.");
        }
    args:
        k->v[i].s = count;
        if (f >= 0 && (count < FN[f].f.min || (FN[f].f.max >= 0 && count > FN[f].f.max))) {
            static char b[120];
            snprintf(b, sizeof(b), "%s needs %s values: %s(%s)", FN[f].f.name, count < FN[f].f.min ? "more" : "fewer",
                FN[f].f.name, FN[f].f.args);
            return fail(k, b);
        }
        return i;
    }
    case TK_OP:
        if (t.op == '(') {
            next(k);
            i = bin(k, 0);
            if (!op_is(k, ')')) return fail(k, "A bracket is not closed.");
            next(k);
            return i;
        }
        if (t.op == '{') {
            i = node(k, N_ARR);
            int rows = 1, cols = 0, c = 0, last = 0;
            next(k);
            for (;;) {
                bool neg = op_is(k, '-');
                if (neg || op_is(k, '+')) next(k);
                if (k->t.t != TK_NUM && k->t.t != TK_STR && k->t.t != TK_NAME && k->t.t != TK_ERR)
                    return fail(k, "Between { and } there may only be numbers and texts.");
                int a = primary(k);
                if (neg) k->v[a].n = -k->v[a].n;
                if (last) k->v[last].next = a;
                else k->v[i].a = a;
                last = a;
                c++;
                if (op_is(k, ',')) {
                    next(k);
                    continue;
                }
                if (cols && c != cols) return fail(k, "The rows between { and } have different lengths.");
                cols = c;
                if (op_is(k, ';')) {
                    rows++;
                    c = 0;
                    next(k);
                    continue;
                }
                if (op_is(k, '}')) {
                    next(k);
                    break;
                }
                return fail(k, "A bracket is not closed.");
            }
            k->v[i].g = (struct area){ rows, cols, 0, 0 };
            return i;
        }
        return fail(k, t.op == ')' ? "There is a bracket too many." : "A value is missing.");
    case TK_END: return fail(k, "Something is missing at the end.");
    }
    return fail(k, "This cannot be read.");
}

static int postfix(struct comp *k) {
    int l = primary(k);
    while (op_is(k, ':')) {
        next(k);
        int r = primary(k), i = node(k, N_SPAN);
        k->v[i].a = l;
        k->v[l].next = r;
        l = i;
    }
    while (op_is(k, '%')) {
        next(k);
        int i = node(k, N_PCT);
        k->v[i].a = l;
        l = i;
    }
    return l;
}

static int unary(struct comp *k) {
    if (op_is(k, '-') || op_is(k, '+')) {
        bool neg = op_is(k, '-');
        if (++k->deep > 150) return fail(k, "This is nested too deeply.");
        next(k);
        int l = unary(k), i = node(k, neg ? N_NEG : N_PLUS);
        k->v[i].a = l;
        k->deep--;
        return i;
    }
    return postfix(k);
}

static int bin(struct comp *k, int lvl) {
    static const char *const OPS[] = { "=<>lgn", "&", "+-", "*/", "^" };
    if (lvl == 5) return unary(k);
    if (!lvl && ++k->deep > 150) return fail(k, "This is nested too deeply.");
    int l = bin(k, lvl + 1);
    while (k->t.t == TK_OP && strchr(OPS[lvl], k->t.op) && !k->err) {
        int op = k->t.op;
        next(k);
        int r = bin(k, lvl + 1), i = node(k, N_BIN);
        k->v[i].k = op;
        k->v[i].a = l;
        k->v[l].next = r;
        l = i;
    }
    if (!lvl) k->deep--;
    return l;
}

static int compile(const char *src, struct comp *k) {
    memset(k, 0, sizeof(*k));
    k->s = src;
    if (strlen(src) > MAXSRC) {
        k->err = "This formula is too long.";
        return -1;
    }
    node(k, N_NONE);
    next(k);
    int r = bin(k, 0);
    if (!k->err && k->t.t != TK_END)
        k->err = op_is(k, ')') ? "There is a bracket too many." : "An operator or a comma is missing.";
    return k->err ? -1 : r;
}

bool fm_ok(const char *src, char *err, int n) {
    struct comp k;
    int r = compile(src, &k);
    bool bad = r < 0;
    if (err) {
        *err = 0;
        if (bad) snprintf(err, n, "%s", k.err);
        else
            for (int i = 0, at = 0; !i;) {
                struct tok t;
                at = fm_tok(src, at, &t);
                if (t.t == TK_END) break;
                if (t.t == TK_FUNC && func_num(src + t.a, t.b - t.a) < 0) {
                    snprintf(err, n, "There is no function “%.*s”.", MIN(t.b - t.a, 40), src + t.a);
                    i = bad = true;
                }
            }
    }
    free(k.v);
    free(k.pool.b);
    return !bad;
}

static void ready(struct formula *f) {
    if (f->ast) return;
    struct comp k;
    f->root = compile(f->src, &k);
    f->ast = k.v ? k.v : calloc(1, sizeof(*f->ast));
    f->pool = k.pool.b;
}

// ---- values of cells ----------------------------------------------------------------------------
static struct val ev(int i);
static struct val scalar(struct val v);

static struct val kept(const struct formula *f) {
    struct val v = { .t = f->t };
    v.n = f->n;
    v.s = f->s ? f->s->s : "";
    return v;
}

struct val fm_last(const struct formula *f) { return f->t == V_NONE ? num(0) : kept(f); }

static struct val form_val(struct formula *f, int sh, int r, int c) {
    if (f->gen == K.b->gen && !f->state) return kept(f);
    if (f->state) return er(E_CIRC);
    if (K.depth >= DEEP || K.nodes > NODES) {
        K.want.sh = sh;
        K.want.r = r;
        K.want.c = c;
        longjmp(K.jmp, 1);
    }
    struct {
        struct formula *f;
        int sh, r, c, arr;
    } was = { K.f, K.sh, K.r, K.c, K.arr };
    struct tmark m = mark();
    ready(f);
    K.f = f;
    K.sh = sh;
    K.r = r;
    K.c = c;
    K.arr = 0;
    f->state = 1;
    K.busy[K.depth++] = f;
    struct val v = f->root < 0 ? er(E_NAME) : scalar(ev(f->root));
    K.depth--;
    f->state = 0;
    if (v.t == V_NONE) v = num(0);
    struct sstr *old = f->s;
    f->s = v.t == V_TEXT ? ss_new(v.s, -1) : NULL;
    ss_free(old);
    f->t = v.t;
    f->n = v.n;
    f->gen = K.b->gen;
    release(m);
    K.f = was.f;
    K.sh = was.sh;
    K.r = was.r;
    K.c = was.c;
    K.arr = was.arr;
    return kept(f);
}

static struct val cell(int sh, int r, int c) {
    if (sh < 0 || sh >= K.b->ns) return er(E_REF);
    const struct wcell *q = cell_at(K.b->s[sh], r, c);
    if (!q) return NONE;
    if (q->t == V_FORM) return form_val(q->f, sh, r, c);
    if (q->t == V_TEXT) return txt(q->s->s);
    struct val v = { .t = q->t };
    v.n = q->n;
    return v;
}

struct val bk_val(struct book *b, int sh, int r, int c) {
    static struct {
        int sh, r, c;
    } *w;
    static int n, cap;
    static struct formula *f;
    if (sh < 0 || sh >= b->ns) return er(E_REF);
    const struct wcell *q = cell_at(b->s[sh], r, c);
    if (!q) return NONE;
    if (q->t != V_FORM) {
        struct val v = { .t = q->t };
        if (q->t == V_TEXT) v.s = q->s->s;
        else v.n = q->n;
        return v;
    }
    if (q->f->gen == b->gen) return kept(q->f);
    // a list of cells to compute, the last one first: a long chain does not need a deep stack
    static struct tmark m;
    struct book *was = K.b;
    K.b = b;
    m = mark();
    n = 0;
    K.want.sh = sh;
    K.want.r = r;
    K.want.c = c;
    for (;;) {
        if (K.want.sh >= 0) {
            if (n == cap) w = realloc(w, (cap = cap ? cap * 2 : 64) * sizeof(*w));
            w[n].sh = K.want.sh;
            w[n].r = K.want.r;
            w[n].c = K.want.c;
            n++;
            K.want.sh = -1;
        }
        if (!n) break;
        f = cell_at(b->s[w[n - 1].sh], w[n - 1].r, w[n - 1].c)->f;
        f->state = 0;
        K.depth = K.nodes = K.names = K.arr = 0;
        K.f = NULL;
        if (setjmp(K.jmp)) {
            for (int i = 0; i < K.depth; i++) K.busy[i]->state = 0;
            f->state = 2;
            release(m);
            continue;
        }
        form_val(f, w[n - 1].sh, w[n - 1].r, w[n - 1].c);
        n--;
    }
    K.b = was;
    return kept(cell_at(b->s[sh], r, c)->f);
}

struct val bk_try(struct book *b, int sh, int r, int c, const char *src) {
    static struct formula *f;
    static struct book *was;
    static int turns;
    fm_free(f);
    f = fm_new(src);
    struct tmark m = mark();
    was = K.b;
    for (turns = 0; turns < 100000; turns++) {
        K.b = b;
        K.depth = K.nodes = K.names = K.arr = 0;
        K.f = NULL;
        K.want.sh = -1;
        if (setjmp(K.jmp)) {
            for (int i = 0; i < K.depth; i++) K.busy[i]->state = 0;
            f->state = 0;
            release(m);
            int s = K.want.sh, y = K.want.r, x = K.want.c;
            bk_val(b, s, y, x);
            continue;
        }
        f->gen = b->gen - 1;
        form_val(f, sh, r, c);
        break;
    }
    K.b = was;
    return kept(f);
}

// ---- ranges -------------------------------------------------------------------------------------
static bool multi(const struct val *v) {
    return v->t == V_ARRAY || (v->t == V_RANGE && (v->g.r0 != v->g.r1 || v->g.c0 != v->g.c1));
}

static void dims(const struct val *v, int *r, int *c) {
    if (v->t == V_RANGE) {
        *r = v->g.r1 - v->g.r0 + 1;
        *c = v->g.c1 - v->g.c0 + 1;
    } else if (v->t == V_ARRAY) {
        *r = v->a->rows;
        *c = v->a->cols;
    } else *r = *c = 1;
}

static struct val at(const struct val *v, int r, int c) {
    if (v->t == V_RANGE) return cell(v->sh, v->g.r0 + r, v->g.c0 + c);
    if (v->t == V_ARRAY) return v->a->v[r * v->a->cols + c];
    return *v;
}

// one row or column stands for all
static struct val spread(const struct val *v, int r, int c) {
    int R, C;
    dims(v, &R, &C);
    if ((r >= R && R > 1) || (c >= C && C > 1)) return er(E_NA);
    return at(v, R == 1 ? 0 : r, C == 1 ? 0 : c);
}

static struct val used(struct val v) {
    if (v.t == V_RANGE && v.sh >= 0 && v.sh < K.b->ns) {
        struct area g = area_clip(K.b->s[v.sh], v.g);
        v.g.r1 = MAX(g.r1, v.g.r0);
        v.g.c1 = MAX(g.c1, v.g.c0);
    }
    return v;
}

static struct val scalar(struct val v) {
    if (v.t == V_ARRAY) return v.a->v[0];
    if (v.t != V_RANGE) return v;
    struct area g = v.g;
    if (g.r0 == g.r1 && g.c0 == g.c1) return cell(v.sh, g.r0, g.c0);
    if (g.c0 == g.c1 && K.r >= g.r0 && K.r <= g.r1) return cell(v.sh, K.r, g.c0);
    if (g.r0 == g.r1 && K.c >= g.c0 && K.c <= g.c1) return cell(v.sh, g.r0, K.c);
    return er(E_VALUE);
}

static struct varr *arr_new(int r, int c) {
    if ((double)r * c > 4e6) return NULL;
    struct varr *a = tmp(sizeof(*a) + (size_t)r * c * sizeof(struct val));
    a->rows = r;
    a->cols = c;
    return a;
}

static struct val arr_val(struct varr *a) {
    struct val v = { .t = V_ARRAY };
    v.a = a;
    return v;
}

// over everything that is not empty
struct walk {
    struct val v;
    int r, c, R, C, i;
    const struct ws *w;
    bool one;
};

static struct walk walk(struct val v) {
    struct walk w = { .v = used(v) };
    dims(&w.v, &w.R, &w.C);
    if (v.t == V_RANGE && v.sh >= 0 && v.sh < K.b->ns) w.w = K.b->s[v.sh];
    w.c = -1;
    w.one = v.t != V_RANGE && v.t != V_ARRAY;
    return w;
}

static bool step(struct walk *w, struct val *o) {
    if (w->one) {
        if (w->i++) return false;
        w->r = w->c = 0;
        *o = w->v;
        return true;
    }
    if (!w->w) {
        if (w->v.t == V_RANGE) {
            if (w->i++) return false;
            *o = er(E_REF);
            return true;
        }
        if (++w->c >= w->C) {
            w->c = 0;
            w->r++;
        }
        if (w->r >= w->R) return false;
        *o = w->v.a->v[w->r * w->C + w->c];
        return true;
    }
    for (; w->r < w->R; w->r++, w->c = -1, w->i = 0) {
        int r = w->v.g.r0 + w->r;
        const struct wrow *q = r < w->w->nrow ? w->w->row[r] : NULL;
        if (!q) continue;
        if (w->c < 0) {
            int lo = 0, hi = q->n;
            while (lo < hi) {
                int m = (lo + hi) / 2;
                if (q->c[m].col < w->v.g.c0) lo = m + 1;
                else hi = m;
            }
            w->i = lo;
        }
        for (; w->i < q->n && q->c[w->i].col <= w->v.g.c1; w->i++) {
            if (q->c[w->i].t == V_NONE) continue;
            w->c = q->c[w->i].col - w->v.g.c0;
            w->i++;
            *o = cell(w->v.sh, r, w->v.g.c0 + w->c);
            return true;
        }
    }
    return false;
}

// ---- turning values into each other -------------------------------------------------------------
static bool to_num(struct val v, double *d) {
    if (v.t == V_NUM || v.t == V_BOOL) {
        *d = v.n;
        return true;
    }
    if (v.t == V_NONE) {
        *d = 0;
        return true;
    }
    return v.t == V_TEXT && num_parse(v.s, d, NULL);
}

static const char *to_text(struct val v) {
    if (v.t == V_TEXT) return v.s;
    if (v.t == V_NONE) return "";
    if (v.t == V_BOOL) return v.n ? "TRUE" : "FALSE";
    if (v.t == V_ERR) return ERR[(int)v.n];
    char b[48];
    snprintf(b, sizeof(b), "%.15g", v.n);
    return txtn(b, strlen(b)).s;
}

static bool to_bool(struct val v, bool *b) {
    if (v.t == V_TEXT) {
        if (!strcasecmp(v.s, "true") || !strcasecmp(v.s, "false")) {
            *b = tolower(*v.s) == 't';
            return true;
        }
        return false;
    }
    *b = v.t != V_NONE && v.n != 0;
    return true;
}

static struct val turn(struct val v, char how) {  // an error when it is not possible
    if (how == 'r') return v.t == V_ERR ? v : v;
    if (how == 'R') return v;
    v = scalar(v);
    if (how == 'e' || v.t == V_ERR) return v;
    double d;
    bool b;
    switch (how) {
    case 'n': return to_num(v, &d) ? num(d) : er(E_VALUE);
    case 't': return txt(to_text(v));
    case 'b': return to_bool(v, &b) ? yes(b) : er(E_VALUE);
    }
    return v;
}

static struct val oper(int op, struct val a, struct val b) {
    if (a.t == V_ERR) return a;
    if (b.t == V_ERR) return b;
    if (op == '&') {
        const char *x = to_text(a), *y = to_text(b);
        int n = strlen(x), m = strlen(y);
        if (n + m > 1 << 20) return er(E_VALUE);
        char *o = tmp(n + m + 1);
        memcpy(o, x, n);
        memcpy(o + n, y, m + 1);
        return txt(o);
    }
    if (strchr("=<>lgn", op)) {
        if (a.t == V_NONE) a = b.t == V_TEXT ? txt("") : b.t == V_BOOL ? yes(false) : num(0);
        if (b.t == V_NONE) b = a.t == V_TEXT ? txt("") : a.t == V_BOOL ? yes(false) : num(0);
        int c = cmp_vals(&a, &b);
        return yes(op == '=' ? c == 0
                : op == 'n'  ? c != 0
                : op == '<'  ? c < 0
                : op == '>'  ? c > 0
                : op == 'l'  ? c <= 0
                             : c >= 0);
    }
    double x, y;
    if (!to_num(a, &x) || !to_num(b, &y)) return er(E_VALUE);
    switch (op) {
    case '+':
    case '-': {
        double r = op == '+' ? x + y : x - y;
        return num(fabs(r) < 4e-16 * MAX(fabs(x), fabs(y)) ? 0 : r);
    }
    case '*': return num(x * y);
    case '/': return y ? num(x / y) : er(E_DIV);
    case '^': return !x && y < 0 ? er(E_DIV) : !x && !y ? er(E_NUM) : num(pow(x, y));
    }
    return er(E_VALUE);
}

static __attribute__((noinline)) struct val oper_all(int op, struct val a, struct val b) {
    a = used(a);
    b = used(b);
    int r, c, R, C;
    dims(&a, &r, &c);
    dims(&b, &R, &C);
    R = MAX(r, R);
    C = MAX(c, C);
    struct varr *o = arr_new(R, C);
    if (!o) return er(E_NUM);
    for (int i = 0; i < R; i++)
        for (int j = 0; j < C; j++) o->v[i * C + j] = oper(op, spread(&a, i, j), spread(&b, i, j));
    return arr_val(o);
}

static struct val sign(int op, struct val v) {
    return op == N_PLUS ? v : op == N_NEG ? oper('*', v, num(-1)) : oper('/', v, num(100));
}

static char spec_at(const char *s, int i) {
    int n = strlen(s);
    bool pair = n && s[n - 1] == '+';
    n -= pair;
    return i < n ? s[i] : pair ? s[n - 2 + (i - n) % 2] : s[n - 1];
}

static __attribute__((noinline)) struct val call(const struct fnode *q) {
    if (q->fn == 0xFFFF) return er(E_NAME);
    const struct fdef *f = &FN[q->fn];
    if (f->lazy) return f->lazy(q);
    int n = q->s, arr = K.arr;
    struct val *a = tmp((n + 2) * sizeof(*a));
    memset(a, 0, (n + 2) * sizeof(*a));
    int i = 0;
    bool many = false;
    for (int k = q->a; k; k = K.f->ast[k].next, i++) {
        char h = spec_at(f->f.spec, i);
        if (h == 'r' || h == 'R') K.arr = 1;
        a[i] = ev(k);
        K.arr = arr;
        if (h == 'r') {
            if (a[i].t == V_ERR) return a[i];
        } else if (h != 'R' && arr && multi(&a[i])) many = true;
    }
    if (!many) {
        for (i = 0; i < n; i++) {
            char h = spec_at(f->f.spec, i);
            if (h == 'r' || h == 'R') continue;
            bool none = a[i].t == V_NONE;
            a[i] = turn(a[i], h);
            if (a[i].t == V_ERR && h != 'e') return a[i];
            if (none && h == 'n') a[i].t = V_NUM;
        }
        return f->fn(a, n);
    }
    int R = 1, C = 1, r, c;
    for (i = 0; i < n; i++)
        if (!strchr("rR", spec_at(f->f.spec, i))) {
            a[i] = used(a[i]);
            dims(&a[i], &r, &c);
            R = MAX(R, r);
            C = MAX(C, c);
        }
    struct varr *o = arr_new(R, C);
    if (!o) return er(E_NUM);
    struct val *b = tmp((n + 2) * sizeof(*b));
    memset(b, 0, (n + 2) * sizeof(*b));
    for (r = 0; r < R; r++)
        for (c = 0; c < C; c++) {
            struct val bad = NONE;
            for (i = 0; i < n && bad.t != V_ERR; i++) {
                char h = spec_at(f->f.spec, i);
                b[i] = strchr("rR", h) ? a[i] : turn(spread(&a[i], r, c), h);
                if (b[i].t == V_ERR && h != 'e') bad = b[i];
            }
            o->v[r * C + c] = bad.t == V_ERR ? bad : scalar(f->fn(b, n));
        }
    return arr_val(o);
}

static __attribute__((noinline)) struct val by_name(const char *s) {
    for (int i = 0; i < K.b->nnm; i++)
        if (!cmp_text(K.b->nm[i].name, s)) {
            struct formula *f = K.b->nm[i].f, *was = K.f;
            if (K.names > 16) return er(E_CIRC);
            ready(f);
            if (f->root < 0) return er(E_NAME);
            K.names++;
            K.f = f;
            struct val v = ev(f->root);
            K.f = was;
            K.names--;
            return v;
        }
    return er(E_NAME);
}

static struct val ev(int i) {
    const struct fnode *q = &K.f->ast[i];
    struct val a, b;
    if (K.nodes > NODES + MAXSRC) return er(E_VALUE);
    K.nodes++;
    switch (q->op) {
    case N_NUM: a = num(q->n); break;
    case N_BOOL: a = yes(q->n); break;
    case N_ERR: a = er(q->n); break;
    case N_STR: a = txt(K.f->pool + q->s - 1); break;
    case N_NAME: a = by_name(K.f->pool + q->s - 1); break;
    case N_CALL: a = call(q); break;
    case N_REF: {
        int sh = q->s ? ws_find(K.b, K.f->pool + q->s - 1, -1) : K.sh;
        if (sh < 0) {
            a = er(E_REF);
            break;
        }
        a = (struct val){ .t = V_RANGE };
        a.sh = sh;
        a.g = q->g;
        break;
    }
    case N_ARR: {
        struct varr *o = arr_new(q->g.r0, q->g.c0);
        int n = 0;
        for (int k = q->a; k; k = K.f->ast[k].next) o->v[n++] = ev(k);
        a = arr_val(o);
        break;
    }
    case N_NEG:
    case N_PLUS:
    case N_PCT:
        a = ev(q->a);
        if (K.arr && multi(&a))
            a = q->op == N_PLUS ? a : oper_all(q->op == N_NEG ? '*' : '/', a, num(q->op == N_NEG ? -1 : 100));
        else a = sign(q->op, scalar(a));
        break;
    case N_SPAN:
        a = ev(q->a);
        b = ev(K.f->ast[q->a].next);
        if (a.t == V_RANGE && b.t == V_RANGE && a.sh == b.sh) {
            a.g.r0 = MIN(a.g.r0, b.g.r0);
            a.g.c0 = MIN(a.g.c0, b.g.c0);
            a.g.r1 = MAX(a.g.r1, b.g.r1);
            a.g.c1 = MAX(a.g.c1, b.g.c1);
        } else a = er(E_REF);
        break;
    case N_BIN:
        a = ev(q->a);
        b = ev(K.f->ast[q->a].next);
        a = K.arr && (multi(&a) || multi(&b)) ? oper_all(q->k, a, b) : oper(q->k, scalar(a), scalar(b));
        break;
    default: a = NONE;
    }
    K.nodes--;
    return a;
}

#include "functions.h"

static int func_num(const char *s, int n) {
    if (n > 6 && !strncasecmp(s, "_xlfn.", 6)) {
        s += 6;
        n -= 6;
        if (n > 6 && !strncasecmp(s, "_xlws.", 6)) {
            s += 6;
            n -= 6;
        }
    }
    char b[24];
    if (n > 20) return -1;
    for (int i = 0; i < n; i++) b[i] = toupper((u8)s[i]);
    b[n] = 0;
    int lo = 0, hi = NFN - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(b, FN[m].f.name);
        if (!c) return m;
        if (c < 0) hi = m - 1;
        else lo = m + 1;
    }
    return -1;
}

const struct func *func_at(int i) { return i >= 0 && i < NFN ? &FN[i].f : NULL; }

const struct func *func_find(const char *s, int n) {
    int i = func_num(s, n < 0 ? (int)strlen(s) : n);
    return i < 0 ? NULL : &FN[i].f;
}

bool func_new(const struct func *f) {
    static const char *const N[] = { "CONCAT", "TEXTJOIN", "IFS", "SWITCH", "MAXIFS", "MINIFS", "XLOOKUP", "XMATCH",
        "STDEV.S", "STDEV.P", "VAR.S", "VAR.P", "MODE.SNGL", "PERCENTILE.INC", "QUARTILE.INC", "RANK.EQ", "NORM.DIST",
        "NORM.S.DIST", "NORM.INV", "NORM.S.INV", "IFNA", "XOR", "DAYS", "ISOWEEKNUM", "UNICHAR", "UNICODE",
        "NUMBERVALUE", "ISFORMULA" };
    for (int i = 0; i < LEN(N); i++)
        if (!strcmp(N[i], f->name)) return true;
    return false;
}
