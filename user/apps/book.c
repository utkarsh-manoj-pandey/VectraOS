// SPDX-License-Identifier: GPL-3.0-or-later
// The book of Sheets: cells in rows, looks, undo, and everything that moves cells around.
#include "sheet.h"

// ---- rows and tables, shared until somebody changes them ----------------------------------------
static void cell_drop(struct wcell *c) {
    if (c->t == V_TEXT) ss_free(c->s);
    else if (c->t == V_FORM) fm_free(c->f);
    c->t = V_NONE;
    c->n = 0;
}

static void row_free(struct wrow *q) {
    if (q && !--q->ref) {
        for (int i = 0; i < q->n; i++) cell_drop(&q->c[i]);
        free(q);
    }
}

void ws_free(struct ws *w) {
    if (!w || --w->ref) return;
    for (int i = 0; i < w->nrow; i++) row_free(w->row[i]);
    for (int i = 0; i < w->nch; i++) chart_drop(w->ch[i]);
    for (int i = 0; i < w->nflt; i++) free(w->flt[i].hide);
    free(w->row);
    free(w->col);
    free(w->join);
    free(w->ch);
    free(w->cf);
    free(w->flt);
    free(w);
}

static void *copy_of(const void *p, size_t n) {
    if (!n) return NULL;
    void *q = malloc(n);
    memcpy(q, p, n);
    return q;
}

struct ws *own_ws(struct book *b, int sh) {
    struct ws *w = b->s[sh], *o;
    if (w->ref == 1) return w;
    o = copy_of(w, sizeof(*w));
    o->ref = 1;
    o->crow = w->nrow;
    o->row = copy_of(w->row, w->nrow * sizeof(*w->row));
    for (int i = 0; i < w->nrow; i++)
        if (o->row[i]) o->row[i]->ref++;
    o->col = copy_of(w->col, w->ncol * sizeof(*w->col));
    o->join = copy_of(w->join, w->njoin * sizeof(*w->join));
    o->cf = copy_of(w->cf, w->ncf * sizeof(*w->cf));
    o->ch = copy_of(w->ch, w->nch * sizeof(*w->ch));
    for (int i = 0; i < w->nch; i++) o->ch[i]->ref++;
    o->flt = copy_of(w->flt, w->nflt * sizeof(*w->flt));
    for (int i = 0; i < w->nflt; i++) o->flt[i].hide = strdup(w->flt[i].hide);
    w->ref--;
    return b->s[sh] = o;
}

static struct wrow *row_new(int cap) {
    struct wrow *q = calloc(1, sizeof(*q) + cap * sizeof(struct wcell));
    q->ref = 1;
    q->cap = cap;
    return q;
}

static struct wrow *row_copy(const struct wrow *q, int cap) {
    struct wrow *o = row_new(MAX(cap, q->n));
    o->n = q->n;
    o->h = q->h;
    o->xf = q->xf;
    o->hidden = q->hidden;
    o->filtered = q->filtered;
    memcpy(o->c, q->c, q->n * sizeof(*q->c));
    for (int i = 0; i < q->n; i++) {
        if (q->c[i].t == V_TEXT) q->c[i].s->ref++;
        else if (q->c[i].t == V_FORM) q->c[i].f->ref++;
    }
    return o;
}

static void rows_need(struct ws *w, int n) {
    if (n <= w->nrow) return;
    if (n > w->crow) {
        w->crow = MIN(MAXROW, MAX(n, w->crow + w->crow / 2 + 32));
        w->row = realloc(w->row, w->crow * sizeof(*w->row));
    }
    memset(w->row + w->nrow, 0, (n - w->nrow) * sizeof(*w->row));
    w->nrow = n;
}

struct wrow *own_row(struct ws *w, int r) {
    rows_need(w, r + 1);
    struct wrow *q = w->row[r];
    if (!q) return w->row[r] = row_new(4);
    if (q->ref > 1) {
        w->row[r] = row_copy(q, q->cap);
        q->ref--;
    }
    return w->row[r];
}

static int find_col(const struct wrow *q, int c) {
    int lo = 0, hi = q->n;
    if (hi && q->c[hi - 1].col < c) return hi;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (q->c[m].col < c) lo = m + 1;
        else hi = m;
    }
    return lo;
}

const struct wcell *cell_at(const struct ws *w, int r, int c) {
    if (r < 0 || r >= w->nrow || !w->row[r]) return NULL;
    const struct wrow *q = w->row[r];
    int i = find_col(q, c);
    return i < q->n && q->c[i].col == c ? &q->c[i] : NULL;
}

int xf_at(const struct ws *w, int r, int c) {
    const struct wcell *k = cell_at(w, r, c);
    if (k) return k->xf;
    if (r >= 0 && r < w->nrow && w->row[r] && w->row[r]->xf) return w->row[r]->xf;
    return c >= 0 && c < w->ncol ? w->col[c].xf : 0;
}

struct wcell *cell_own(struct ws *w, int r, int c) {
    int xf = xf_at(w, r, c);
    struct wrow *q = own_row(w, r);
    int i = find_col(q, c);
    if (i < q->n && q->c[i].col == c) return &q->c[i];
    if (q->n == q->cap) {
        int cap = q->cap * 2 + 4;
        q = w->row[r] = realloc(q, sizeof(*q) + cap * sizeof(struct wcell));
        q->cap = cap;
    }
    memmove(&q->c[i + 1], &q->c[i], (q->n - i) * sizeof(*q->c));
    q->n++;
    q->c[i] = (struct wcell){ .col = c, .xf = xf };
    w->maxc = MAX(w->maxc, c + 1);
    return &q->c[i];
}

void cell_set(struct ws *w, int r, int c, struct val v) {
    if (v.t == V_NONE && !cell_at(w, r, c)) return;
    struct wcell *k = cell_own(w, r, c);
    struct sstr *s = v.t == V_TEXT ? ss_new(v.s, -1) : NULL;
    cell_drop(k);
    k->t = v.t;
    if (s) k->s = s;
    else k->n = v.n;
}

void cell_formula(struct ws *w, int r, int c, const char *src) {
    struct formula *f = fm_new(src);
    struct wcell *k = cell_own(w, r, c);
    cell_drop(k);
    k->t = V_FORM;
    k->f = f;
}

static struct wcol *col_own(struct ws *w, int c) {
    if (c >= w->ncol) {
        w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
        memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
        w->ncol = c + 1;
    }
    return &w->col[c];
}

// ---- the book and its history -------------------------------------------------------------------
int ws_find(const struct book *b, const char *name, int n) {
    char t[128];
    snprintf(t, sizeof(t), "%.*s", n < 0 ? 127 : MIN(n, 127), name);
    for (int i = 0; i < b->ns; i++)
        if (!cmp_text(b->s[i]->name, t)) return i;
    return -1;
}

static struct chart *own_chart(struct ws *w, int i) {
    if (w->ch[i]->ref > 1) {
        struct chart *n = chart_copy(w->ch[i]);
        w->ch[i]->ref--;
        w->ch[i] = n;
    }
    return w->ch[i];
}

static void chart_moves(
    struct book *b, int i, const int *map, int n) {  // of table i; map: the new numbers of the tables, -1 gone
    for (int j = 0; j < b->s[i]->nch; j++) {
        struct chart *k = b->s[i]->ch[j];
        const struct cref *q;
        bool any = k->sh >= 0 && k->sh < n && map[k->sh] != k->sh;
        for (int m = 0; k->set && (q = cset_ref(k->set, m)); m++) any |= q->sh >= 0 && q->sh < n && map[q->sh] != q->sh;
        if (!any) continue;
        k = own_chart(own_ws(b, i), j);
        if (k->sh >= 0 && k->sh < n) k->sh = map[k->sh];
        struct cref *o;
        if (own_set(k))
            for (int m = 0; (o = cset_ref(k->set, m)); m++)
                if (o->sh >= 0 && o->sh < n) o->sh = map[o->sh];
    }
}

// tables from `at` on have moved by `by`; -1: the table at-1 is gone
static void chart_sheets(struct book *b, int at, int by) {
    int n = b->ns + 1, map[n];
    for (int i = 0; i < n; i++) map[i] = i >= at ? i + by : by < 0 && i == at - 1 ? -1 : i;
    for (int i = 0; i < b->ns; i++) chart_moves(b, i, map, n);
}

static void put_ws(struct book *b, struct ws *w, int at) {
    b->s = realloc(b->s, (b->ns + 1) * sizeof(*b->s));
    memmove(b->s + at + 1, b->s + at, (b->ns - at) * sizeof(*b->s));
    b->s[at] = w;
    b->ns++;
    if (at < b->ns - 1) chart_sheets(b, at, 1);
}

struct ws *ws_new(struct book *b, const char *name, int at) {
    struct ws *w = calloc(1, sizeof(*w));
    w->ref = 1;
    w->dw = 66;
    w->dh = 16;
    w->zoom = 1;
    w->filter.r1 = -1;
    if (name && *name && ws_find(b, name, -1) < 0) snprintf(w->name, sizeof(w->name), "%s", name);
    else
        for (int i = 1; i < 10000; i++) {
            snprintf(
                w->name, sizeof(w->name), "%.50s%s%d", name && *name ? name : "Sheet", " ", name && *name ? i + 1 : i);
            if (ws_find(b, w->name, -1) < 0) break;
        }
    put_ws(b, w, at);
    return w;
}

struct book *bk_new(void) {
    struct book *b = calloc(1, sizeof(*b));
    b->gen = 1;
    b->xf = calloc(1, sizeof(*b->xf));
    b->nxf = 1;
    b->xf[0].size = 22;
    b->fmt = calloc(1, sizeof(*b->fmt));
    b->fmt[0] = strdup("General");
    b->nfmt = 1;
    strcpy(b->font[0], "Inter");
    b->nfont = 1;
    ws_new(b, NULL, 0);
    return b;
}

static void state_free(struct bstate *q) {
    for (int i = 0; i < q->ns; i++) ws_free(q->s[i]);
    for (int i = 0; i < q->nnm; i++) fm_free(q->nm[i].f);
    free(q->s);
    free(q->nm);
    memset(q, 0, sizeof(*q));
}

static struct bstate state_ref(const struct bstate *q) {
    struct bstate o = *q;
    o.s = copy_of(q->s, q->ns * sizeof(*q->s));
    for (int i = 0; i < q->ns; i++) q->s[i]->ref++;
    o.nm = copy_of(q->nm, q->nnm * sizeof(*q->nm));
    for (int i = 0; i < q->nnm; i++) q->nm[i].f->ref++;
    return o;
}

static struct bstate live(const struct book *b) { return (struct bstate){ b->s, b->ns, b->cur, b->nm, b->nnm, b->id }; }

static void enter(struct book *b, const struct bstate *q) {
    b->s = q->s;
    b->ns = q->ns;
    b->cur = q->cur;
    b->nm = q->nm;
    b->nnm = q->nnm;
    b->id = q->id;
}

void bk_free(struct book *b) {
    if (!b) return;
    struct bstate q = live(b);
    state_free(&q);
    for (int i = 0; i < b->nu; i++) state_free(&b->u[i]);
    for (int i = 0; i < b->nfmt; i++) free(b->fmt[i]);
    free(b->u);
    free(b->fmt);
    free(b->xf);
    free(b);
}

void bk_touch(struct book *b) { b->gen++; }

void bk_begin(struct book *b) {
    for (int i = b->at; i < b->nu; i++) state_free(&b->u[i]);
    size_t cost = 0;
    int first = b->at;
    while (first > 0 && b->at - first < 400 && cost < 48u << 20) {
        first--;
        for (int i = 0; i < b->u[first].ns; i++) cost += b->u[first].s[i]->nrow * sizeof(void *) + 2000;
    }
    if (first > 0) {
        for (int i = 0; i < first; i++) state_free(&b->u[i]);
        memmove(b->u, b->u + first, (b->at - first) * sizeof(*b->u));
        b->at -= first;
    }
    b->u = realloc(b->u, (b->at + 2) * sizeof(*b->u));
    struct bstate q = live(b);
    b->u[b->at] = state_ref(&q);
    b->nu = ++b->at;
    b->id = ++b->ids;
}

bool bk_undo(struct book *b, bool redo) {
    if (redo ? b->at + 1 >= b->nu : !b->at) return false;
    if (b->at == b->nu) {
        struct bstate q = live(b);
        b->u[b->nu++] = state_ref(&q);
    }
    b->at += redo ? 1 : -1;
    struct bstate old = live(b), q = state_ref(&b->u[b->at]);
    enter(b, &q);
    state_free(&old);
    b->cur = MIN(b->cur, b->ns - 1);
    b->gen++;
    return true;
}

bool bk_dirty(const struct book *b) { return b->id != b->saved; }

void bk_ready(struct book *b) {
    for (int i = 0; i < b->nu; i++) state_free(&b->u[i]);
    b->nu = b->at = 0;
    b->saved = b->id = ++b->ids;
    b->gen++;
    if (!b->ns) ws_new(b, NULL, 0);
    b->cur = CLAMP(b->cur, 0, b->ns - 1);
}

bool bk_name(struct book *b, const char *name, const char *src) {
    struct tok t;
    struct area g;
    if (!isalpha((u8)*name) && *name != '_' && (u8)*name < 0x80) return false;
    int e = fm_tok(name, 0, &t);
    if (t.t != TK_NAME || name[e] || strlen(name) > 60 || area_parse(name, &g) || !strcasecmp(name, "true") ||
        !strcasecmp(name, "false"))
        return false;
    int i = 0;
    while (i < b->nnm && cmp_text(b->nm[i].name, name)) i++;
    if (!src) {
        if (i < b->nnm) {
            fm_free(b->nm[i].f);
            memmove(b->nm + i, b->nm + i + 1, (--b->nnm - i) * sizeof(*b->nm));
        }
    } else {
        if (i == b->nnm) {
            b->nm = realloc(b->nm, (i + 1) * sizeof(*b->nm));
            b->nnm++;
        } else fm_free(b->nm[i].f);
        snprintf(b->nm[i].name, sizeof(b->nm[i].name), "%s", name);
        b->nm[i].f = fm_new(src);
    }
    b->gen++;
    return true;
}

// ---- looks --------------------------------------------------------------------------------------
int xf_id(struct book *b, struct xf x) {
    static int last;
    if (last < b->nxf && !memcmp(&b->xf[last], &x, sizeof(x))) return last;
    for (int i = 0; i < b->nxf; i++)
        if (!memcmp(&b->xf[i], &x, sizeof(x))) return last = i;
    if (b->nxf >= 65000) return 0;
    b->xf = realloc(b->xf, (b->nxf + 1) * sizeof(*b->xf));
    b->xf[b->nxf] = x;
    return last = b->nxf++;
}

int fmt_id(struct book *b, const char *code) {
    if (!code || !*code || !strcasecmp(code, "General")) return 0;
    for (int i = 1; i < b->nfmt; i++)
        if (!strcmp(b->fmt[i], code)) return i;
    if (b->nfmt >= 4000) return 0;
    b->fmt = realloc(b->fmt, (b->nfmt + 1) * sizeof(*b->fmt));
    b->fmt[b->nfmt] = strdup(code);
    return b->nfmt++;
}

int bk_font(struct book *b, const char *name) {
    for (int i = 0; i < b->nfont; i++)
        if (!strcasecmp(b->font[i], name)) return i;
    if (b->nfont >= 16) return 0;
    snprintf(b->font[b->nfont], sizeof(b->font[0]), "%s", name);
    b->ft[b->nfont] = fnt_of(name);
    return b->nfont++;
}

static struct xf changed(struct xf q, int what, const struct xf *x, int fl) {
    if (what & XF_ALL) return *x;
    if (what & XF_FL) q.fl = (q.fl & ~fl) | (x->fl & fl);
    if (what & XF_COL) q.col = x->col;
    if (what & XF_BG) q.bg = x->bg;
    if (what & XF_FMT) q.fmt = x->fmt;
    if (what & XF_SIZE) q.size = x->size;
    if (what & XF_FONT) q.font = x->font;
    if (what & XF_ALIGN) q.align = x->align;
    if (what & XF_VALIGN) q.valign = x->valign;
    if (what & XF_WRAP) q.wrap = x->wrap;
    if (what & XF_INDENT) q.indent = x->indent;
    return q;
}

static bool whole_cols(struct area g) { return g.r0 == 0 && g.r1 == MAXROW - 1; }
static bool whole_rows(struct area g) { return g.c0 == 0 && g.c1 == MAXCOL - 1; }

static void border(struct book *b, struct ws *w, int r, int c, int side, int kind, color col) {
    if (r < 0 || c < 0 || r >= MAXROW || c >= MAXCOL) return;
    if (!kind && !b->xf[xf_at(w, r, c)].b[side]) return;
    struct wcell *k = cell_own(w, r, c);
    struct xf x = b->xf[k->xf];
    x.b[side] = kind;
    if (kind) x.bc = col;
    k->xf = xf_id(b, x);
}

void area_look(struct book *b, int sh, struct area g, int what, struct xf x, int fl) {
    struct ws *w = own_ws(b, sh);
    int *map = NULL, nmap = 0;
#define TURNED(id)                                                \
    ({                                                            \
        int _i = (id);                                            \
        if (_i >= nmap) {                                         \
            map = realloc(map, (_i + 64) * sizeof(int));          \
            for (int _k = nmap; _k < _i + 64; _k++) map[_k] = -1; \
            nmap = _i + 64;                                       \
        }                                                         \
        if (map[_i] < 0) {                                        \
            int _n = xf_id(b, changed(b->xf[_i], what, &x, fl));  \
            map[_i] = _n;                                         \
        }                                                         \
        map[_i];                                                  \
    })
    if (what & XF_BORDER) {
        g.r1 = MIN(g.r1, MAX(g.r0 + 2000, w->nrow));
        g.c1 = MIN(g.c1, MAX(g.c0 + 200, w->maxc));
        int kind = x.b[0] ? x.b[0] : 1;
        bool none = fl == BO_NONE;
        for (int r = g.r0; r <= g.r1; r++)
            for (int c = g.c0; c <= g.c1; c++) {
                bool T_ = r == g.r0, B_ = r == g.r1, L_ = c == g.c0, R_ = c == g.c1;
                if (none) {
                    for (int i = 0; i < 4; i++) border(b, w, r, c, i, 0, 0);
                    if (T_) border(b, w, r - 1, c, BD_BOTTOM, 0, 0);
                    if (B_) border(b, w, r + 1, c, BD_TOP, 0, 0);
                    if (L_) border(b, w, r, c - 1, BD_RIGHT, 0, 0);
                    if (R_) border(b, w, r, c + 1, BD_LEFT, 0, 0);
                    continue;
                }
                bool all = fl == BO_ALL, out = fl == BO_OUTER, in = fl == BO_INNER;
                if (all || (out && T_) || (in && !T_) || (fl == BO_TOP && T_)) border(b, w, r, c, BD_TOP, kind, x.bc);
                if (all || (out && B_) || (in && !B_) || ((fl == BO_BOTTOM || fl == BO_BOTTOM2) && B_))
                    border(b, w, r, c, BD_BOTTOM, fl == BO_BOTTOM2 ? 4 : kind, x.bc);
                if (all || (out && L_) || (in && !L_) || (fl == BO_LEFT && L_)) border(b, w, r, c, BD_LEFT, kind, x.bc);
                if (all || (out && R_) || (in && !R_) || (fl == BO_RIGHT && R_))
                    border(b, w, r, c, BD_RIGHT, kind, x.bc);
            }
        return;
    }
    if (whole_cols(g)) {  // the look of the columns, and of the cells and rows that have their own
        for (int c = g.c0; c <= g.c1; c++) {
            struct wcol *k = col_own(w, c);
            k->xf = TURNED(k->xf);
        }
        for (int r = 0; r < w->nrow; r++) {
            if (!w->row[r]) continue;
            struct wrow *q = w->row[r];
            if (q->xf && !whole_rows(g))
                for (int c = g.c0; c <= MIN(g.c1, MAX(w->maxc, g.c0 + 50)); c++) cell_own(w, r, c);
            q = w->row[r];
            bool any = q->xf;
            for (int i = find_col(q, g.c0); i < q->n && q->c[i].col <= g.c1; i++) any = true;
            if (!any) continue;
            q = own_row(w, r);
            if (whole_rows(g) && q->xf) q->xf = TURNED(q->xf);
            for (int i = find_col(q, g.c0); i < q->n && q->c[i].col <= g.c1; i++) q->c[i].xf = TURNED(q->c[i].xf);
        }
    } else if (whole_rows(g)) {
        g.r1 = MIN(g.r1, MAX(w->nrow, g.r0 + 1000));
        for (int r = g.r0; r <= g.r1; r++) {
            struct wrow *q = own_row(w, r);
            q->xf = TURNED(q->xf);
            for (int i = 0; i < q->n; i++) q->c[i].xf = TURNED(q->c[i].xf);
        }
    } else {
        g.r1 = MIN(g.r1, MAX(w->nrow, g.r0 + 20000));
        g.c1 = MIN(g.c1, MAX(w->maxc, g.c0 + 500));
        for (int r = g.r0; r <= g.r1; r++)
            for (int c = g.c0; c <= g.c1; c++) {
                int id = xf_at(w, r, c), n = TURNED(id);
                if (n != id) cell_own(w, r, c)->xf = n;
            }
    }
    free(map);
#undef TURNED
}

void area_clear(struct book *b, int sh, struct area g, bool look) {
    struct ws *w = own_ws(b, sh);
    if (look && whole_cols(g))
        for (int c = g.c0; c <= MIN(g.c1, w->ncol - 1); c++) w->col[c].xf = 0;
    for (int r = g.r0; r <= MIN(g.r1, w->nrow - 1); r++) {
        struct wrow *q = w->row[r];
        if (!q) continue;
        int i = find_col(q, g.c0), j = i;
        while (j < q->n && q->c[j].col <= g.c1) j++;
        if (i == j && !(look && q->xf && whole_rows(g))) continue;
        q = own_row(w, r);
        if (look && whole_rows(g)) q->xf = 0;
        for (int k = i; k < j; k++) cell_drop(&q->c[k]);
        if (look && !q->xf) {
            memmove(&q->c[i], &q->c[j], (q->n - j) * sizeof(*q->c));
            q->n -= j - i;
        } else if (look)
            for (int k = i; k < j; k++) q->c[k].xf = 0;
    }
    b->gen++;
}

struct area area_used(const struct ws *w) {
    struct area g = { 0, 0, -1, -1 };
    for (int r = 0; r < w->nrow; r++)
        if (w->row[r])
            for (int i = w->row[r]->n - 1; i >= 0; i--)
                if (w->row[r]->c[i].t != V_NONE) {
                    g.r1 = r;
                    g.c1 = MAX(g.c1, w->row[r]->c[i].col);
                    break;
                }
    return g;
}

struct area area_clip(const struct ws *w, struct area g) {
    g.r1 = MIN(g.r1, w->nrow - 1);
    g.c1 = MIN(g.c1, w->maxc - 1);
    return g;
}

// ---- what somebody types, what the table shows --------------------------------------------------
static char *tidy(const char *src) {  // SUM(A1:B2) from sum(a1:b2)
    struct str o = { 0 };
    int at = 0, done = 0, brace = 0;
    struct tok t;
    for (;;) {
        at = fm_tok(src, at, &t);
        if (t.t == TK_END) break;
        if (t.t == TK_OP && (t.op == '{' || t.op == '}')) brace += t.op == '{' ? 1 : -1;
        bool semi = t.t == TK_OP && t.op == ';' && !brace,
             up = t.t == TK_FUNC || t.t == TK_REF ||
            (t.t == TK_NAME &&
                (!strncasecmp(src + t.a, "true", t.b - t.a) || !strncasecmp(src + t.a, "false", t.b - t.a)));
        if (!semi && !up) continue;
        put(&o, src + done, t.a - done);
        int from = t.a;
        if (t.shn) {
            from = t.sha + t.shn;
            put(&o, src + t.a, from - t.a);
        }
        for (int i = from; i < t.b; i++) {
            char c = semi ? ',' : toupper((u8)src[i]);
            put(&o, &c, 1);
        }
        done = t.b;
    }
    put(&o, src + done, -1);
    return o.b;
}

// a sum of money is money, a day plus 3 is a day
static const char *guess_fmt(struct book *b, int sh, const char *src) {
    static const char *const DAYS[] = { "TODAY", "DATE", "EDATE", "EOMONTH", "WORKDAY", "DATEVALUE" },
                             *const SAME[] = { "SUM", "AVERAGE", "MIN", "MAX", "MEDIAN", "ROUND", "ROUNDUP",
                                 "ROUNDDOWN", "SUMIF", "SUMIFS", "AVERAGEIF", "LARGE", "SMALL", "ABS", "SUBTOTAL",
                                 "MAXIFS", "MINIFS", "INDEX", "STDEV", "MODE" };
    int at = 0, days = 0, minus = 0, n = 0;
    bool times = false, over = false;
    const char *money = NULL, *first = NULL, *day = NULL;
    struct tok t;
    for (;; n++) {
        at = fm_tok(src, at, &t);
        if (t.t == TK_END) break;
        if (t.t == TK_FUNC) {
            bool ok = false;
            for (int i = 0; i < LEN(DAYS); i++)
                if (strlen(DAYS[i]) == t.b - t.a && !strncmp(src + t.a, DAYS[i], t.b - t.a)) ok = true;
            bool now = t.b - t.a == 3 && !strncmp(src + t.a, "NOW", 3);
            if (ok || now) {
                days++;
                if (!day)
                    day = now         ? month_first ? "mm/dd/yyyy h:mm" : "dd/mm/yyyy h:mm"
                        : month_first ? "mm/dd/yyyy"
                                      : "dd/mm/yyyy";
                for (int deep = 0; t.t != TK_END;) {
                    at = fm_tok(src, at, &t);
                    if (t.t == TK_OP && t.op == '(') deep++;
                    if (t.t == TK_OP && t.op == ')' && --deep <= 0) break;
                }
                continue;
            }
            if (!n &&
                ((t.b - t.a == 3 && !strncmp(src + t.a, "PMT", 3)) ||
                    (t.b - t.a == 2 && (!strncmp(src + t.a, "FV", 2) || !strncmp(src + t.a, "PV", 2)))))
                return "#,##0.00";
            for (int i = 0; i < LEN(SAME); i++)
                if (strlen(SAME[i]) == t.b - t.a && !strncmp(src + t.a, SAME[i], t.b - t.a)) ok = true;
            if (!ok) return NULL;
        }
        if (t.t == TK_OP) {
            if (strchr("=<>lgn&", t.op)) return NULL;
            if (t.op == '*') times = true;
            if (t.op == '/') over = true;
            if (t.op == '-') minus++;
        }
        if (t.t != TK_REF) continue;
        int s = t.shn ? ws_find(b, src + t.sha, t.shn) : sh;
        if (s < 0) continue;
        const char *f = b->fmt[b->xf[xf_at(b->s[s], t.g.r0, t.g.c0)].fmt];
        if (!strcasecmp(f, "General")) {
            if (!first) first = "";
            continue;
        }
        if (fmt_date(f)) {
            days++;
            if (!day) day = f;
        } else if (strchr(f, '"') || strstr(f, "[$") || strchr(f, '$')) {
            if (money && over) return NULL;
            money = f;
        } else if (!first || !*first) first = strchr(f, '%') && (times || over) ? NULL : f;
    }
    if (days) return times || over || (minus && days > 1) ? NULL : day;
    if (money) return money;
    return first && *first && !((times || over) && strchr(first, '%')) ? first : NULL;
}

void cell_type(struct book *b, int sh, int r, int c, const char *text) {
    struct ws *w = own_ws(b, sh);
    struct xf x = b->xf[xf_at(w, r, c)];
    bool plain = !strcmp(b->fmt[x.fmt], "@");
    const char *f = NULL;
    b->gen++;
    if (*text == '=' && text[1] && !plain) {
        char *t = tidy(text + 1);
        for (int i = 0; i < 6 && !fm_ok(t, NULL, 0); i++) {
            char *q = malloc(strlen(t) + 2);
            sprintf(q, "%s)", t);
            if (fm_ok(q, NULL, 0) || i < 5) {
                free(t);
                t = q;
            } else free(q);
        }
        if (!fm_ok(t, NULL, 0)) {
            free(t);
            t = tidy(text + 1);
        }
        f = x.fmt ? NULL : guess_fmt(b, sh, t);
        cell_formula(w, r, c, t);
        free(t);
        if (f) {
            x.fmt = fmt_id(b, f);
            cell_own(w, r, c)->xf = xf_id(b, x);
        }
        return;
    }
    struct val v = { 0 };
    if (plain && *text) {
        v.t = V_TEXT;
        v.s = text;
    } else v = typed(text, &f);
    if (v.t == V_NUM && !f && strchr(b->fmt[x.fmt], '%')) v.n = strtod(num_str(round_dec(v.n / 100, 17)), NULL);
    cell_set(w, r, c, v);
    if (v.t == V_NUM && f && (!x.fmt || (fmt_date(f) && !fmt_date(b->fmt[x.fmt])))) {
        x.fmt = fmt_id(b, f);
        cell_own(w, r, c)->xf = xf_id(b, x);
    }
}

char *cell_source(struct book *b, int sh, int r, int c) {
    const struct wcell *k = cell_at(b->s[sh], r, c);
    if (!k || k->t == V_NONE) return strdup("");
    char o[640];
    if (k->t == V_FORM) {
        char *s = malloc(strlen(k->f->src) + 2);
        sprintf(s, "=%s", k->f->src);
        return s;
    }
    const char *f = b->fmt[b->xf[k->xf].fmt];
    if (k->t == V_TEXT) {
        bool q = strcmp(f, "@") && (*k->s->s == '=' || *k->s->s == '\'' || typed(k->s->s, NULL).t != V_TEXT);
        if (!q) return strdup(k->s->s);
        char *s = malloc(k->s->n + 2);
        sprintf(s, "'%s", k->s->s);
        return s;
    }
    struct val v = { .t = k->t };
    v.n = k->n;
    if (k->t != V_NUM) {
        fmt_val(o, sizeof(o), &v, NULL, NULL);
        return strdup(o);
    }
    if (fmt_date(f)) {
        double d;
        static const char *const TRY[] = { "", "yyyy-mm-dd", "h:mm", "h:mm:ss", "[h]:mm:ss", "yyyy-mm-dd h:mm",
            "yyyy-mm-dd h:mm:ss" };
        for (int i = 0; i < LEN(TRY); i++) {
            fmt_val(o, sizeof(o), &v, i ? TRY[i] : f, NULL);
            if (num_parse(o, &d, NULL) && fabs(d - v.n) < 1e-9) return strdup(o);
        }
    }
    if (strchr(f, '%')) {
        snprintf(o, sizeof(o), "%s%%", num_str(round_dec(v.n * 100, 13)));
        return strdup(o);
    }
    return strdup(num_str(v.n));
}

int cell_text(struct book *b, int sh, int r, int c, char *o, int size, color *col, struct val *v) {
    struct val own;
    if (!v) v = &own;
    *v = bk_val(b, sh, r, c);
    if (v->t == V_NONE) {
        *o = 0;
        return 0;
    }
    return fmt_val(o, size, v, b->fmt[b->xf[xf_at(b->s[sh], r, c)].fmt], col);
}

// ---- joined cells -------------------------------------------------------------------------------
static bool touch(struct area a, struct area b) { return a.r0 <= b.r1 && b.r0 <= a.r1 && a.c0 <= b.c1 && b.c0 <= a.c1; }

const struct area *join_at(const struct ws *w, int r, int c) {
    for (int i = 0; i < w->njoin; i++)
        if (r >= w->join[i].r0 && r <= w->join[i].r1 && c >= w->join[i].c0 && c <= w->join[i].c1) return &w->join[i];
    return NULL;
}

void across_in(struct ws *w, struct across *g, int r, int c, bool on, bool text) {
    if (g->on && on && !text && r == g->r && c == g->c1 + 1) {
        g->c1 = c;
        return;
    }
    if (g->on && g->c1 > g->c0) {
        w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
        w->join[w->njoin++] = (struct area){ g->r, g->c0, g->r, g->c1 };
    }
    *g = (struct across){ r, c, c, on && text && r >= 0 };
}

void area_join(struct book *b, int sh, struct area g, bool on) {
    struct ws *w = own_ws(b, sh);
    int k = 0;
    for (int i = 0; i < w->njoin; i++)
        if (!touch(w->join[i], g)) w->join[k++] = w->join[i];
    w->njoin = k;
    if (!on || (g.r0 == g.r1 && g.c0 == g.c1)) return;
    w->join = realloc(w->join, (k + 1) * sizeof(*w->join));
    w->join[w->njoin++] = g;
    bool have = false;
    const struct wcell *q = cell_at(w, g.r0, g.c0);
    have = q && q->t != V_NONE;
    for (int r = g.r0; r <= MIN(g.r1, w->nrow - 1); r++)
        for (int c = g.c0; c <= MIN(g.c1, w->maxc - 1); c++) {
            if (r == g.r0 && c == g.c0) continue;
            q = cell_at(w, r, c);
            if (!q || q->t == V_NONE) continue;
            if (!have) {
                struct wcell t = *q;
                if (t.t == V_TEXT) t.s->ref++;
                else if (t.t == V_FORM) t.f->ref++;
                struct wcell *o = cell_own(w, g.r0, g.c0);
                o->t = t.t;
                o->n = t.n;
                if (t.t == V_TEXT) o->s = t.s;
                else if (t.t == V_FORM) o->f = t.f;
                have = true;
            }
            cell_drop(cell_own(w, r, c));
        }
    b->gen++;
}

// ---- rows and columns in between ----------------------------------------------------------------
// all formulas and names; target: the table that s means
static void rewrite(struct book *b, struct shift *s, int target) {
    for (int i = 0; i < b->ns; i++) {
        s->here = i == target && s->kind != SH_NAME;
        for (int r = 0; r < b->s[i]->nrow; r++) {
            const struct wrow *q = b->s[i]->row[r];
            if (!q) continue;
            for (int j = 0; j < q->n; j++) {
                if (q->c[j].t != V_FORM) continue;
                char *n = fm_shift(q->c[j].f->src, s);
                if (!n) continue;
                q = own_row(own_ws(b, i), r);
                struct formula *f = fm_new(n);
                free(n);
                fm_free(q->c[j].f);
                ((struct wrow *)q)->c[j].f = f;
            }
        }
    }
    s->here = false;
    for (int i = 0; i < b->nnm; i++) {
        char *n = fm_shift(b->nm[i].f->src, s);
        if (n) {
            fm_free(b->nm[i].f);
            b->nm[i].f = fm_new(n);
            free(n);
        }
    }
    b->gen++;
}

static void spans(struct book *b, int sh, bool rows, int at, int n) {  // what else knows places in the table
    struct ws *w = own_ws(b, sh);
    int lim = rows ? MAXROW : MAXCOL, k = 0;
#define SPAN(g)                                                                  \
    ({                                                                           \
        struct area _w = (g);                                                    \
        bool _ok = true;                                                         \
        int *_a = rows ? &(g).r0 : &(g).c0, *_b = rows ? &(g).r1 : &(g).c1;      \
        if (!(*_a == 0 && *_b == lim - 1)) _ok = span_shift(_a, _b, at, n, lim); \
        if (!_ok) (g) = _w;                                                      \
        _ok;                                                                     \
    })
    for (int i = 0; i < w->njoin; i++)
        if (SPAN(w->join[i]) && (w->join[i].r0 != w->join[i].r1 || w->join[i].c0 != w->join[i].c1))
            w->join[k++] = w->join[i];
    w->njoin = k;
    k = 0;
    for (int i = 0; i < w->ncf; i++)
        if (SPAN(w->cf[i].g)) w->cf[k++] = w->cf[i];
    w->ncf = k;
    if (w->filtering) {
        if (!SPAN(w->filter) || (rows && n < 0 && w->filter.r0 >= at && w->filter.r0 < at - n)) w->filtering = false;
        else if (!rows) {
            k = 0;
            for (int i = 0; i < w->nflt; i++) {
                int a = w->flt[i].col, z = a;
                if (span_shift(&a, &z, at, n, lim)) {
                    w->flt[k] = w->flt[i];
                    w->flt[k++].col = a;
                } else free(w->flt[i].hide);
            }
            w->nflt = k;
        }
    }
    int *f = rows ? &w->fr : &w->fc;
    if (at < *f) *f = MAX(n > 0 ? *f + n : MAX(at, *f + n), 0);
    for (int i = 0; i < b->ns; i++)
        for (int j = 0; j < b->s[i]->nch; j++) {
            struct chart *q = b->s[i]->ch[j];
            struct cref *o;
            bool any = q->sh == sh;
            for (int m = 0; q->set && (o = cset_ref(q->set, m)); m++) any |= o->sh == sh;
            if (!any) continue;
            q = own_chart(own_ws(b, i), j);
            if (q->sh == sh) SPAN(q->data);
            if (own_set(q))
                for (int m = 0; (o = cset_ref(q->set, m)); m++)
                    if (o->sh == sh) SPAN(o->g);
        }
#undef SPAN
}

void rows_insert(struct book *b, int sh, int at, int n) {
    if (!n) return;
    struct ws *w = own_ws(b, sh);
    if (n < 0) n = -MIN(-n, MAXROW - at);
    else n = MIN(n, MAXROW - at);
    spans(b, sh, true, at, n);
    w = b->s[sh];
    if (n < 0) {
        int e = MIN(at - n, w->nrow);
        for (int r = at; r < e; r++) row_free(w->row[r]);
        if (at < w->nrow) {
            memmove(w->row + at, w->row + e, (w->nrow - e) * sizeof(*w->row));
            w->nrow -= e - at;
        }
    } else if (at < w->nrow || (at && at <= w->nrow)) {
        int old = w->nrow;
        rows_need(w, MIN(old + n, MAXROW));
        for (int r = w->nrow; r < old + n; r++) row_free(w->row[r - n]);
        memmove(w->row + at + n, w->row + at, (w->nrow - at - n) * sizeof(*w->row));
        memset(w->row + at, 0, n * sizeof(*w->row));
        const struct wrow *up = at ? w->row[at - 1] : NULL;
        if (up)
            for (int r = at; r < at + n; r++) {
                struct wrow *q = row_new(up->n);
                q->xf = up->xf;
                q->h = up->h;
                for (int i = 0; i < up->n; i++)
                    if (up->c[i].xf) q->c[q->n++] = (struct wcell){ .col = up->c[i].col, .xf = up->c[i].xf };
                if (!q->n && !q->xf && !q->h) free(q);
                else w->row[r] = q;
            }
    }
    struct shift s = { .kind = SH_ROWS, .sheet = b->s[sh]->name, .at = at, .n = n };
    char name[64];
    snprintf(name, sizeof(name), "%s", b->s[sh]->name);
    s.sheet = name;
    rewrite(b, &s, sh);
}

void cols_insert(struct book *b, int sh, int at, int n) {
    if (!n) return;
    if (n < 0) n = -MIN(-n, MAXCOL - at);
    else n = MIN(n, MAXCOL - at);
    spans(b, sh, false, at, n);
    struct ws *w = b->s[sh];
    for (int r = 0; r < w->nrow; r++) {
        struct wrow *q = w->row[r];
        if (!q) continue;
        if (n > 0 && at && !(q->xf)) {
            int x = xf_at(w, r, at - 1);
            int base = at - 1 < w->ncol ? w->col[at - 1].xf : 0;
            q = own_row(w, r);
            int i = find_col(q, at), z = q->n;
            while (z > i && q->c[z - 1].col + n >= MAXCOL) cell_drop(&q->c[--z]);
            q->n = z;
            for (int j = i; j < q->n; j++) q->c[j].col += n;
            if (x != base)
                for (int k = 0; k < n; k++) cell_own(w, r, at + k)->xf = x;
            continue;
        }
        if (find_col(q, at) == q->n) continue;
        q = own_row(w, r);
        int i = find_col(q, at), j = i;
        if (n < 0) {
            while (j < q->n && q->c[j].col < at - n) cell_drop(&q->c[j++]);
            memmove(&q->c[i], &q->c[j], (q->n - j) * sizeof(*q->c));
            q->n -= j - i;
        } else {
            int z = q->n;
            while (z > i && q->c[z - 1].col + n >= MAXCOL) cell_drop(&q->c[--z]);
            q->n = z;
        }
        for (; i < q->n; i++) q->c[i].col += n;
    }
    if (n > 0) w->maxc = MIN(MAXCOL, w->maxc + n);
    if (at < w->ncol) {
        if (n < 0) {
            int e = MIN(at - n, w->ncol);
            memmove(w->col + at, w->col + e, (w->ncol - e) * sizeof(*w->col));
            w->ncol -= e - at;
        } else {
            int old = w->ncol, top = MIN(old + n, MAXCOL);
            col_own(w, top - 1);
            memmove(w->col + at + n, w->col + at, MAX(0, top - at - n) * sizeof(*w->col));
            for (int c = at; c < at + n; c++) {
                w->col[c] = at ? w->col[at - 1] : (struct wcol){ 0 };
                w->col[c].hidden = false;
            }
        }
    } else if (n > 0 && at && at - 1 < w->ncol)
        for (int c = at; c < at + n; c++) {
            struct wcol k = w->col[at - 1];
            *col_own(w, c) = k;
            w->col[c].hidden = false;
        }
    char name[64];
    snprintf(name, sizeof(name), "%s", w->name);
    struct shift s = { .kind = SH_COLS, .sheet = name, .at = at, .n = n };
    rewrite(b, &s, sh);
}

void ws_name(struct book *b, int sh, const char *name) {
    char to[64];
    int n = 0;
    for (const char *p = name; *p && n < 62; p++)
        if (!strchr("[]*?:/\\", *p)) to[n++] = *p;
    while (n && ((to[n - 1] & 0xC0) == 0x80 && n >= 62)) n--;
    while (n && to[n - 1] == ' ') n--;
    to[n] = 0;
    if (!n) return;
    int k = ws_find(b, to, -1);
    if (k >= 0 && k != sh) return;
    char from[64];
    snprintf(from, sizeof(from), "%s", b->s[sh]->name);
    struct shift s = { .kind = SH_NAME, .sheet = from, .to = to };
    rewrite(b, &s, sh);
    snprintf(own_ws(b, sh)->name, 64, "%s", to);
}

void ws_drop(struct book *b, int sh) {
    if (b->ns < 2) return;
    ws_free(b->s[sh]);
    memmove(b->s + sh, b->s + sh + 1, (--b->ns - sh) * sizeof(*b->s));
    chart_sheets(b, sh + 1, -1);
    if (b->cur > sh || b->cur == b->ns) b->cur--;
    b->gen++;
}

void ws_copy(struct book *b, int sh) {
    char name[64];
    snprintf(name, sizeof(name), "%.50s copy", b->s[sh]->name);
    b->s[sh]->ref++;
    struct ws *w = b->s[sh];
    put_ws(b, w, sh + 1);
    w = own_ws(b, sh + 1);
    for (int i = 2; ws_find(b, name, -1) >= 0; i++) snprintf(name, sizeof(name), "%.46s copy %d", b->s[sh]->name, i);
    snprintf(w->name, sizeof(w->name), "%s", name);
    // a formula has one result, so two cells never share one
    for (int r = 0; r < w->nrow; r++)
        if (w->row[r]) {
            bool any = false;
            for (int i = 0; i < w->row[r]->n; i++) any |= w->row[r]->c[i].t == V_FORM;
            if (!any) continue;
            struct wrow *q = own_row(w, r);
            for (int i = 0; i < q->n; i++)
                if (q->c[i].t == V_FORM) {
                    struct formula *f = fm_new(q->c[i].f->src);
                    fm_free(q->c[i].f);
                    q->c[i].f = f;
                }
        }
    int map[b->ns];
    for (int i = 0; i < b->ns; i++) map[i] = i == sh ? sh + 1 : i;
    chart_moves(b, sh + 1, map, b->ns);
    b->cur = sh + 1;
    b->gen++;
}

void ws_move(struct book *b, int from, int to) {
    if (from == to) return;
    struct ws *w = b->s[from];
    int n = b->ns, map[n];
    for (int i = 0; i < n; i++) map[i] = i == from ? to : i > from && i <= to ? i - 1 : i < from && i >= to ? i + 1 : i;
    memmove(b->s + from, b->s + from + 1, (n - from - 1) * sizeof(*b->s));
    memmove(b->s + to + 1, b->s + to, (n - 1 - to) * sizeof(*b->s));
    b->s[to] = w;
    b->cur = map[b->cur];
    for (int i = 0; i < n; i++) chart_moves(b, i, map, n);
    b->gen++;
}

// ---- moving cells -------------------------------------------------------------------------------
// q NULL: an empty cell with the look xf
static void place(struct ws *w, int r, int c, const struct wcell *q, int xf, int what, int dr, int dc) {
    struct wcell *o;
    if (what == PA_LOOK) {
        if (xf || cell_at(w, r, c)) cell_own(w, r, c)->xf = xf;
        return;
    }
    if (!q || q->t == V_NONE) {
        if (!cell_at(w, r, c) && (what == PA_VALUES || !xf)) return;
        o = cell_own(w, r, c);
        cell_drop(o);
        if (what != PA_VALUES) o->xf = xf;
        return;
    }
    struct wcell k = *q;
    if (k.t == V_FORM && what == PA_VALUES) {
        cell_set(w, r, c, fm_last(k.f));
        return;
    }
    if (k.t == V_TEXT) k.s->ref++;
    if (k.t == V_FORM) {
        struct shift s = { .kind = SH_COPY, .dr = dr, .dc = dc };
        char *n = fm_shift(k.f->src, &s);
        k.f = fm_new(n ? n : k.f->src);
        free(n);
    }
    o = cell_own(w, r, c);
    cell_drop(o);
    o->t = k.t;
    if (k.t == V_TEXT) o->s = k.s;
    else if (k.t == V_FORM) o->f = k.f;
    else o->n = k.n;
    if (what != PA_VALUES) o->xf = xf;
}

void area_paste(struct book *b, int sh, int r, int c, const struct ws *from, struct area g, int what) {
    struct ws *w = own_ws(b, sh);
    struct ws *src = (struct ws *)from;
    src->ref++;
    bool turn = what == PA_TURN;
    struct area u = area_clip(src, g);
    int h = g.r1 - g.r0 + 1, n = g.c1 - g.c0 + 1;
    if (whole_cols(g)) h = MAX(1, MAX(u.r1 + 1, w->nrow));
    if (whole_rows(g)) n = MAX(1, MAX(u.c1 + 1, w->maxc));
    h = MIN(h, (turn ? MAXCOL - c : MAXROW - r));
    n = MIN(n, turn ? MAXROW - r : MAXCOL - c);
    if ((what == PA_ALL || turn) && w->njoin + src->njoin) {
        struct area to = { r, c, r + (turn ? n : h) - 1, c + (turn ? h : n) - 1 };
        area_join(b, sh, to, false);
        w = b->s[sh];
        for (int i = 0; i < src->njoin; i++) {
            struct area j = src->join[i];
            if (j.r0 < g.r0 || j.r1 > g.r1 || j.c0 < g.c0 || j.c1 > g.c1) continue;
            j = (struct area){ j.r0 - g.r0, j.c0 - g.c0, j.r1 - g.r0, j.c1 - g.c0 };
            if (turn) j = (struct area){ j.c0, j.r0, j.c1, j.r1 };
            j.r0 += r;
            j.r1 += r;
            j.c0 += c;
            j.c1 += c;
            if (j.r1 >= MAXROW || j.c1 >= MAXCOL) continue;
            w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
            w->join[w->njoin++] = j;
        }
    }
    bool up = r > g.r0, left = c > g.c0;  // the source may be a part of the target: start at the far end
    for (int i = 0; i < h; i++)
        for (int j = 0; j < n; j++) {
            int y = up ? h - 1 - i : i, x = left ? n - 1 - j : j, R = r + (turn ? x : y), C = c + (turn ? y : x);
            if (R >= MAXROW || C >= MAXCOL) continue;
            const struct wcell *q = cell_at(src, g.r0 + y, g.c0 + x);
            struct wcell k;
            if (q) {
                k = *q;
                q = &k;
            }
            place(w, R, C, q, xf_at(src, g.r0 + y, g.c0 + x), turn ? PA_ALL : what, R - g.r0 - y, C - g.c0 - x);
        }
    if (what == PA_ALL && whole_cols(g))
        for (int x = 0; x < n && g.c0 + x < src->ncol; x++) {
            struct wcol k = src->col[g.c0 + x];
            *col_own(w, c + x) = k;
        }
    if (what == PA_ALL && whole_rows(g))
        for (int y = 0; y < h && g.r0 + y < src->nrow; y++)
            if (src->row[g.r0 + y]) {
                float hh = src->row[g.r0 + y]->h;
                own_row(w, r + y)->h = hh;
            }
    ws_free(src);
    b->gen++;
}

void area_carry(struct book *b, int sh, int r, int c, int fsh, struct area g) {
    struct area u = area_clip(b->s[fsh], g);
    if (whole_cols(g)) g.r1 = MAX(u.r1, 0);
    if (whole_rows(g)) g.c1 = MAX(u.c1, 0);
    int h = g.r1 - g.r0 + 1, n = g.c1 - g.c0 + 1;
    if (r + h > MAXROW || c + n > MAXCOL) return;
    struct ws *src = b->s[fsh];
    src->ref++;
    struct ws *w = own_ws(b, fsh);
    int nj = 0;
    struct area *js = malloc((w->njoin + 1) * sizeof(*js));
    char was[64], now[64];
    snprintf(was, sizeof(was), "%s", w->name);
    snprintf(now, sizeof(now), "%s", b->s[sh]->name);
    for (int i = 0; i < w->njoin; i++)
        if (w->join[i].r0 >= g.r0 && w->join[i].r1 <= g.r1 && w->join[i].c0 >= g.c0 && w->join[i].c1 <= g.c1)
            js[nj++] = w->join[i];
    area_join(b, fsh, g, false);
    area_clear(b, fsh, g, true);
    area_join(b, sh, (struct area){ r, c, r + h - 1, c + n - 1 }, false);
    w = own_ws(b, sh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < n; x++) {
            const struct wcell *q = cell_at(src, g.r0 + y, g.c0 + x);
            int xf = xf_at(src, g.r0 + y, g.c0 + x);
            if (q && q->t == V_FORM) {
                char *s = NULL;
                if (sh != fsh) {
                    struct shift k = {
                        .kind = SH_MOVE, .sheet = was, .to = was, .here = true, .g = { 0, 0, MAXROW - 1, MAXCOL - 1 }
                    };
                    s = fm_shift(q->f->src, &k);
                }
                struct formula *f = s ? fm_new(s) : NULL;
                free(s);
                if (!f) {
                    f = q->f;
                    f->ref++;
                }
                struct wcell *o = cell_own(w, r + y, c + x);
                cell_drop(o);
                o->t = V_FORM;
                o->f = f;
                o->xf = xf;
            } else place(w, r + y, c + x, q, xf, PA_ALL, 0, 0);
        }
    for (int i = 0; i < nj; i++) {
        struct area j = { js[i].r0 - g.r0 + r, js[i].c0 - g.c0 + c, js[i].r1 - g.r0 + r, js[i].c1 - g.c0 + c };
        w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
        w->join[w->njoin++] = j;
    }
    free(js);
    ws_free(src);
    struct shift s = {
        .kind = SH_MOVE, .sheet = was, .to = sh != fsh ? now : NULL, .g = g, .dr = r - g.r0, .dc = c - g.c0
    };
    rewrite(b, &s, fsh);
}

// ---- filling ------------------------------------------------------------------------------------
static const char *const LISTS[][13] = { { "January", "February", "March", "April", "May", "June", "July", "August",
                                             "September", "October", "November", "December" },
    { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" },
    { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" },
    { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" }, { "Q1", "Q2", "Q3", "Q4" } };

static int in_list(const char *s, int *l, int *n) {
    for (int i = 0; i < LEN(LISTS); i++) {
        int k = 0;
        while (LISTS[i][k]) k++;
        for (int j = 0; j < k; j++)
            if (!cmp_text(s, LISTS[i][j])) {
                *l = i;
                *n = k;
                return j;
            }
    }
    return -1;
}

static bool tail_num(const char *s, int *at, double *v) {
    int n = strlen(s), i = n;
    while (i && isdigit((u8)s[i - 1])) i--;
    if (i == n || n - i > 9) return false;
    *at = i;
    *v = atof(s + i);
    return true;
}

// 0 repeat, 1 numbers, 2 months, 3 text with a number, 4 a list
struct series {
    int kind, n, list, len;
    double first, step;
    int m0, mstep;
};

static struct series series_of(struct book *b, const struct ws *w, int r, int c, int dr, int dc, int n) {
    struct series q = { .n = n };
    const struct wcell *a = cell_at(w, r, c);
    if (!a) return q;
    double v[2] = { 0 };
    int at0 = 0;
    if (a->t == V_NUM) {
        bool day = fmt_date(b->fmt[b->xf[a->xf].fmt]);
        if (n == 1) {
            if (!day) return q;
            q.first = a->n;
            q.step = a->n < 1 && a->n >= 0 ? 1 / 24.0 : 1;
            q.kind = 1;
            return q;
        }
        for (int i = 0; i < n; i++) {
            const struct wcell *k = cell_at(w, r + i * dr, c + i * dc);
            if (!k || k->t != V_NUM) return q;
            if (i < 2) v[i] = k->n;
            else if (fabs(k->n - (v[0] + i * (v[1] - v[0]))) > 1e-9 * MAX(1, fabs(k->n))) v[1] = NAN;
        }
        q.first = v[0];
        q.step = v[1] - v[0];
        if (day && v[0] >= 61) {
            int y0, m0, d0, w0, y1, m1, d1;
            const struct wcell *z = cell_at(w, r + dr, c + dc);
            day_split(v[0], &y0, &m0, &d0, &w0);
            day_split(z->n, &y1, &m1, &d1, &w0);
            int ms = (y1 - y0) * 12 + m1 - m0;
            bool ok = ms && d0 == d1;
            for (int i = 2; ok && i < n; i++) {
                int y, m, d;
                day_split(cell_at(w, r + i * dr, c + i * dc)->n, &y, &m, &d, &w0);
                ok = d == d0 && (y - y0) * 12 + m - m0 == i * ms;
            }
            if (ok) {
                q.kind = 2;
                q.mstep = ms;
                return q;
            }
        }
        if (isnan(v[1])) {
            double sx = 0, sy = 0, xx = 0, xy = 0;
            if (day) return q;
            for (int i = 0; i < n; i++) {
                double y = cell_at(w, r + i * dr, c + i * dc)->n;
                sx += i;
                sy += y;
                xx += (double)i * i;
                xy += i * y;
            }
            q.step = (n * xy - sx * sy) / (n * xx - sx * sx);
            q.first = (sy - q.step * sx) / n;
        }
        q.kind = 1;
        return q;
    }
    if (a->t != V_TEXT) return q;
    int l, len, p = in_list(a->s->s, &l, &len);
    if (p >= 0) {
        int st = 1;
        if (n > 1) {
            const struct wcell *k = cell_at(w, r + dr, c + dc);
            int l2, n2, p2 = k && k->t == V_TEXT ? in_list(k->s->s, &l2, &n2) : -1;
            if (p2 < 0 || (l2 != l && strcmp(LISTS[l][p2], k->s->s))) return q;
            st = p2 - p;
            for (int i = 2; i < n; i++) {
                k = cell_at(w, r + i * dr, c + i * dc);
                if (!k || k->t != V_TEXT || cmp_text(k->s->s, LISTS[l][((p + i * st) % len + len) % len])) return q;
            }
        }
        q.kind = 4;
        q.list = l;
        q.len = len;
        q.first = p;
        q.step = st;
        return q;
    }
    if (!tail_num(a->s->s, &at0, &v[0])) return q;
    double st = 1;
    for (int i = 1; i < n; i++) {
        const struct wcell *k = cell_at(w, r + i * dr, c + i * dc);
        int at;
        double x;
        if (!k || k->t != V_TEXT || !tail_num(k->s->s, &at, &x) || at != at0 || strncmp(k->s->s, a->s->s, at)) return q;
        if (i == 1) st = x - v[0];
        else if (x != v[0] + i * st) return q;
    }
    q.kind = 3;
    q.first = v[0];
    q.step = st;
    q.list = at0;
    return q;
}

void area_fill(struct book *b, int sh, struct area f, struct area t) {
    struct ws *w = own_ws(b, sh);
    struct ws *src = w;
    src->ref++;
    w = own_ws(b, sh);
    bool down = t.c0 == f.c0 && t.c1 == f.c1;
    int lines = down ? f.c1 - f.c0 + 1 : f.r1 - f.r0 + 1, n = down ? f.r1 - f.r0 + 1 : f.c1 - f.c0 + 1, dr = down,
        dc = !down, lo = down ? t.r0 - f.r0 : t.c0 - f.c0, hi = down ? t.r1 - f.r0 : t.c1 - f.c0;
    for (int l = 0; l < lines; l++) {
        int r = f.r0 + (down ? 0 : l), c = f.c0 + (down ? l : 0);
        struct series q = series_of(b, src, r, c, dr, dc, n);
        for (int i = lo; i <= hi; i++) {
            if (i >= 0 && i < n) {
                i = n - 1;
                continue;
            }
            int k = (i % n + n) % n, R = r + i * dr, C = c + i * dc, sr = r + k * dr, sc = c + k * dc;
            const struct wcell *a = cell_at(src, sr, sc);
            int xf = xf_at(src, sr, sc);
            struct val v = { .t = V_NUM };
            if (q.kind == 1) {
                v.n = q.first + i * q.step;
                if (fabs(v.n) < 1e-12 * MAX(fabs(q.first), fabs(i * q.step))) v.n = 0;
                v.n = strtod(({
                    static char z[40];
                    snprintf(z, sizeof(z), "%.14g", v.n);
                    z;
                }),
                    NULL);
                if (fmt_date(b->fmt[b->xf[xf].fmt])) v.n = q.first + i * q.step;
            } else if (q.kind == 2) {
                int y, m, d, wd;
                day_split(q.first, &y, &m, &d, &wd);
                m += i * q.mstep;
                double e = day_num(y, m + 1, 1) - day_num(y, m, 1);
                v.n = day_num(y, m, 1) + MIN(d, e) - 1;
            } else if (q.kind == 3) {
                const char *s = a->s->s;
                double x = q.first + i * q.step;
                int wd = strlen(s) - q.list;
                bool pad = s[q.list] == '0';
                v.t = V_TEXT;
                v.s = sfmt(pad ? "%.*s%0*.0f" : "%.*s%*.0f", q.list, s, pad ? wd : 0, fabs(x));
            } else if (q.kind == 4) {
                v.t = V_TEXT;
                v.s = LISTS[q.list][(((int)q.first + i * (int)q.step) % q.len + q.len) % q.len];
            } else {
                place(w, R, C, a, xf, PA_ALL, R - sr, C - sc);
                continue;
            }
            cell_set(w, R, C, v);
            cell_own(w, R, C)->xf = xf;
        }
    }
    ws_free(src);
    b->gen++;
}

// ---- sorting and filtering ----------------------------------------------------------------------
struct key {
    int row, nby;
    const bool *down;
    struct val v[4];
};

static int by_key(const void *a, const void *b) {
    const struct key *x = a, *y = b;
    for (int i = 0; i < x->nby; i++) {
        bool nx = x->v[i].t == V_NONE, ny = y->v[i].t == V_NONE;
        if (nx || ny) {
            if (nx && ny) continue;
            return nx ? 1 : -1;
        }
        int c = cmp_vals(&x->v[i], &y->v[i]);
        if (c) return x->down[i] ? -c : c;
    }
    return x->row - y->row;
}

bool area_sort(struct book *b, int sh, struct area g, bool head, const int *by, const bool *down, int nby) {
    struct area u = area_clip(b->s[sh], g);
    g.r1 = u.r1;
    if (whole_rows(g)) g.c1 = u.c1;
    if (head) g.r0++;
    int n = g.r1 - g.r0 + 1;
    if (n < 2) return true;
    for (int i = 0; i < b->s[sh]->njoin; i++)
        if (touch(b->s[sh]->join[i], g)) return false;
    struct key *k = calloc(n, sizeof(*k));
    nby = MIN(nby, 4);
    for (int i = 0; i < n; i++) {
        k[i].row = g.r0 + i;
        k[i].nby = nby;
        k[i].down = down;
        for (int j = 0; j < nby; j++) k[i].v[j] = bk_val(b, sh, g.r0 + i, by[j]);
    }
    qsort(k, n, sizeof(*k), by_key);
    struct ws *w = own_ws(b, sh), *src = w;
    src->ref++;
    w = own_ws(b, sh);
    for (int i = 0; i < n; i++) {
        if (k[i].row == g.r0 + i) continue;
        for (int c = g.c0; c <= g.c1; c++) {
            const struct wcell *q = cell_at(src, k[i].row, c);
            if (!q && !cell_at(w, g.r0 + i, c)) continue;
            place(w, g.r0 + i, c, q, xf_at(src, k[i].row, c), PA_ALL, g.r0 + i - k[i].row, 0);
        }
    }
    free(k);
    ws_free(src);
    b->gen++;
    return true;
}

bool filter_hides(const struct filt *f, const char *t) {
    int n = strlen(t);
    if (!n) return f->blank;
    for (const char *p = f->hide; *p;) {
        int l = strcspn(p, "\n");
        if (l == n && !strncmp(p, t, n)) return true;
        p += l;
        if (*p) p++;
    }
    return false;
}

void filter_run(struct book *b, int sh) {
    struct ws *w = b->s[sh];
    struct area g = area_clip(w, w->filter);
    char t[600];
    for (int r = 0; r < w->nrow; r++) {
        bool hide = false;
        if (w->filtering && r > g.r0 && r <= g.r1)
            for (int i = 0; i < w->nflt && !hide; i++) {
                struct val v;
                cell_text(b, sh, r, w->flt[i].col, t, sizeof(t), NULL, &v);
                for (char *q = t; *q; q++)
                    if (*q == '\n') *q = ' ';
                hide = filter_hides(&w->flt[i], t);
            }
        if (w->row[r] ? w->row[r]->filtered == hide : !hide) continue;
        own_ws(b, sh);
        w = b->s[sh];
        own_row(w, r)->filtered = hide;
    }
}

// ---- looks that depend on the value -------------------------------------------------------------
static struct {
    const struct book *b;
    u32 gen;
    int sh, i;
    double lo, hi, cut;
    int n;
    double *v;
    char **t;
    int nt;
} CC;

static int num_order(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static int text_order(const void *a, const void *b) { return cmp_text(*(char *const *)a, *(char *const *)b); }

static void survey(struct book *b, int sh, int i) {  // smallest, largest, all values of the range of a rule
    if (CC.b == b && CC.gen == b->gen && CC.sh == sh && CC.i == i) return;
    for (int k = 0; k < CC.nt; k++) free(CC.t[k]);
    CC.nt = CC.n = 0;
    CC.b = b;
    CC.gen = b->gen;
    CC.sh = sh;
    CC.i = i;
    const struct cond *q = &b->s[sh]->cf[i];
    struct area g = area_clip(b->s[sh], q->g);
    int cap = 0, ct = 0;
    for (int r = g.r0; r <= g.r1; r++)
        for (int c = g.c0; c <= g.c1; c++) {
            struct val v = bk_val(b, sh, r, c);
            if (v.t == V_NUM) {
                if (CC.n == cap) CC.v = realloc(CC.v, (cap = cap * 2 + 64) * sizeof(double));
                CC.v[CC.n++] = v.n;
            } else if (v.t == V_TEXT && q->kind == CF_DOUBLE) {
                if (CC.nt == ct) CC.t = realloc(CC.t, (ct = ct * 2 + 64) * sizeof(char *));
                CC.t[CC.nt++] = strdup(v.s);
            }
        }
    qsort(CC.v, CC.n, sizeof(double), num_order);
    if (CC.nt) qsort(CC.t, CC.nt, sizeof(char *), text_order);
    CC.lo = CC.n ? CC.v[0] : 0;
    CC.hi = CC.n ? CC.v[CC.n - 1] : 0;
    CC.cut = CC.n ? CC.v[MAX(0, CC.n - (int)q->a)] : 0;
}

struct xf cond_xf(struct book *b, int sh, int r, int c, const struct val *v, struct xf x, float *bar, color *barcol) {
    const struct ws *w = b->s[sh];
    for (int i = 0; i < w->ncf; i++) {
        const struct cond *q = &w->cf[i];
        if (r < q->g.r0 || r > q->g.r1 || c < q->g.c0 || c > q->g.c1) continue;
        bool on = false, n = v->t == V_NUM;
        switch (q->kind) {
        case CF_GREATER: on = n && v->n > q->a; break;
        case CF_LESS: on = n && v->n < q->a; break;
        case CF_BETWEEN: on = n && v->n >= MIN(q->a, q->b) && v->n <= MAX(q->a, q->b); break;
        case CF_EQUAL:
            on = n ? v->n == q->a && !*q->text : v->t == V_TEXT && *q->text && !cmp_text(v->s, q->text);
            break;
        case CF_TEXT: on = v->t == V_TEXT && has_text(v->s, q->text); break;
        case CF_TOP:
            survey(b, sh, i);
            on = n && CC.n && v->n >= CC.cut;
            break;
        case CF_DOUBLE:
            survey(b, sh, i);
            if (n) {
                double *p = bsearch(&v->n, CC.v, CC.n, sizeof(double), num_order);
                on = p && ((p > CC.v && p[-1] == *p) || (p + 1 < CC.v + CC.n && p[1] == *p));
            } else if (v->t == V_TEXT) {
                char *s = (char *)v->s, **p = bsearch(&s, CC.t, CC.nt, sizeof(char *), text_order);
                on = p && ((p > CC.t && !cmp_text(p[-1], s)) || (p + 1 < CC.t + CC.nt && !cmp_text(p[1], s)));
            }
            break;
        case CF_SCALE:
            if (n) {
                survey(b, sh, i);
                double t = CC.hi > CC.lo ? (v->n - CC.lo) / (CC.hi - CC.lo) : 0.5;
                x.bg = mix(q->col, q->bg, t);
            }
            break;
        case CF_BARS:
            if (n) {
                survey(b, sh, i);
                double hi = MAX(CC.hi, 0), lo = MIN(CC.lo, 0);
                *bar = hi > lo ? clampf((v->n - lo) / (hi - lo), 0.005f, 1) : 0;
                *barcol = q->bg;
            }
            break;
        }
        if (on) {
            if (q->col) x.col = q->col;
            if (q->bg) x.bg = q->bg;
        }
    }
    return x;
}
