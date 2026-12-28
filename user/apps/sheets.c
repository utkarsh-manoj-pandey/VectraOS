// SPDX-License-Identifier: GPL-3.0-or-later
// Sheets: tables with formulas and charts. Reads xlsx, ods, csv and tsv; writes xlsx, csv, tsv and pdf.
#include "office.h"
#include "sheet.h"

enum { DR_NONE, DR_CELLS, DR_COLS, DR_ROWS, DR_FILL, DR_CARRY, DR_WIDTH, DR_HEIGHT, DR_POINT, DR_CHART, DR_EDIT };
enum { SIDE_NONE, SIDE_CHART, SIDE_RULES };
static struct book *b;

// the cell that is being typed into; quick: arrows leave the cell; pa..pb: the reference that arrows and clicks change;
// pr, pc, qr, qc: the cells it stands for
static struct {
    bool on, quick, bar, point, chosen;
    char t[8192];
    int cur, sel, r, c, sh, pa, pb, pr, pc, qr, qc, pick;
    float sx, bx;
    double blink;
    struct rect box;
} E;

// what the mouse is dragging
static struct {
    int k, r, c, r1, c1, part, tr, tc;
    float x, y, x0, y0, w, h;
    bool moved;
} D;

// copied cells
static struct {
    struct ws *w;
    struct area g;
    bool cut;
    char *text;
    u32 gen, id;
    int sh;
} K;

static int picked_chart = -1, side, matches, tab_c = -1;
static bool reveal, finding, cased;
static char find[200], repl[200];
static float want_x, want_y;
static struct rect grid;
static char name_buf[80];

// the dialogs for sorting and filtering
static struct {
    bool open, head;
    struct area g;
    int by[3], down[3], n;
} SO;

static struct {
    bool open, blank, all;
    int col;
    char q[80];
    char **v;
    u8 *on;
    int *cnt, n, nblank;
    struct rect at;
    struct scroll sc;
} FI;

static struct {
    bool open, fmt;
    char q[60], code[90];
    struct scroll sc;
    int sel;
} DL;

static bool names_open;
static int ask_what;
static char ask_buf[90];
static int ask_tab;
static const char *money = "$";
#define W (b->s[b->cur])
#define EACH(r, c, g)                      \
    for (int r = (g).r0; r <= (g).r1; r++) \
        for (int c = (g).c0; c <= (g).c1; c++)

// ---- the selection ------------------------------------------------------------------------------
static struct area one(int r, int c) { return (struct area){ r, c, r, c }; }
static bool same_area(struct area a, struct area c) { return !memcmp(&a, &c, sizeof(a)); }

static struct area wide(const struct ws *w, struct area g) {  // joined cells belong to it as a whole
    if (g.r1 - g.r0 == MAXROW - 1 || g.c1 - g.c0 == MAXCOL - 1) return g;
    for (bool more = true; more;) {
        more = false;
        for (int i = 0; i < w->njoin; i++) {
            struct area j = w->join[i];
            if (j.r0 > g.r1 || j.r1 < g.r0 || j.c0 > g.c1 || j.c1 < g.c0) continue;
            struct area o = g;
            g.r0 = MIN(g.r0, j.r0);
            g.c0 = MIN(g.c0, j.c0);
            g.r1 = MAX(g.r1, j.r1);
            g.c1 = MAX(g.c1, j.c1);
            more |= !same_area(o, g);
        }
    }
    return g;
}

static struct area span(int r, int c, int r1, int c1) {
    return (struct area){ MIN(r, r1), MIN(c, c1), MAX(r, r1), MAX(c, c1) };
}

// the selection while the current cell walks through it
static struct {
    bool on;
    int sh, r, c;
    struct area g;
} KEEP;

static struct area sel(void) {
    const struct ws *w = W;
    if (KEEP.on && KEEP.sh == b->cur && KEEP.r == w->cr && KEEP.c == w->cc && w->ar == w->cr && w->ac == w->cc)
        return KEEP.g;
    return wide(w, span(w->cr, w->cc, w->ar, w->ac));
}

static void hold_sel(struct area g, int r, int c) {
    struct ws *w = W;
    w->cr = w->ar = r;
    w->cc = w->ac = c;
    KEEP.on = true;
    KEEP.sh = b->cur;
    KEEP.r = r;
    KEEP.c = c;
    KEEP.g = g;
}

static bool whole_c(struct area g) { return g.r0 == 0 && g.r1 == MAXROW - 1; }
static bool whole_r(struct area g) { return g.c0 == 0 && g.c1 == MAXCOL - 1; }

static bool many(void) {
    struct area g = sel(), j = join_or(W, W->cr, W->cc);
    return !same_area(g, j);
}

static bool shut(int r, int c) { return row_y(r + 1) <= row_y(r) || col_x(c + 1) <= col_x(c); }  // hidden

static void go(int r, int c, bool grow) {
    struct ws *w = W;
    KEEP.on = false;
    r = CLAMP(r, 0, MAXROW - 1);
    c = CLAMP(c, 0, MAXCOL - 1);
    if (grow) {
        w->ar = r;
        w->ac = c;
    } else {
        struct area j = join_or(w, r, c);
        w->cr = w->ar = j.r0;
        w->cc = w->ac = j.c0;
    }
    reveal = true;
    picked_chart = -1;
    if (side == SIDE_CHART) side = SIDE_NONE;
    tab_c = -1;
}

static void pick_area(struct area g) {
    struct ws *w = W;
    KEEP.on = false;
    w->cr = g.r0;
    w->cc = g.c0;
    w->ar = g.r1;
    w->ac = g.c1;
}

static bool full(int r, int c) {
    const struct wcell *k = cell_at(W, r, c);
    return k && k->t != V_NONE;
}

static void step(int dr, int dc, bool grow, bool jump) {
    struct ws *w = W;
    int r = grow ? w->ar : w->cr, c = grow ? w->ac : w->cc;
    struct area j = join_or(w, r, c), u = area_used(w);
    if (grow) j = one(r, c);
    int lr = MAX(u.r1, 0), lc = MAX(u.c1, 0);
    pos_ready(b, b->cur);
    if (jump) {
        r = dr > 0 ? j.r1 : dr < 0 ? j.r0 : r;
        c = dc > 0 ? j.c1 : dc < 0 ? j.c0 : c;
        int r1 = r + dr, c1 = c + dc;
        bool in = full(r, c) && full(r1, c1);
        if (!in) {
            r = r1;
            c = c1;
            while (r >= 0 && c >= 0 && r <= lr && c <= lc && !full(r, c)) {
                r += dr;
                c += dc;
            }
            if (dr > 0 && r > lr) r = MAX(lr, r1 - 1);
            if (dc > 0 && c > lc) c = MAX(lc, c1 - 1);
        } else
            while (full(r + dr, c + dc)) {
                r += dr;
                c += dc;
            }
        go(r, c, grow);
        return;
    }
    for (int i = 0; i < 100000; i++) {
        r = dr > 0 ? (i ? r : j.r1) + 1 : dr < 0 ? (i ? r : j.r0) - 1 : r;
        c = dc > 0 ? (i ? c : j.c1) + 1 : dc < 0 ? (i ? c : j.c0) - 1 : c;
        if (r < 0 || c < 0 || r >= MAXROW || c >= MAXCOL) return;
        if (!shut(r, c)) break;
    }
    go(r, c, grow);
}

static void next_in(int d, bool across) {  // Enter and Tab walk through the selected cells
    struct ws *w = W;
    struct area g = sel();
    int r = w->cr, c = w->cc;
    for (int i = 0; i < 100000; i++) {
        if (across) {
            c += d;
            if (c > g.c1) {
                c = g.c0;
                r++;
            }
            if (c < g.c0) {
                c = g.c1;
                r--;
            }
        } else {
            r += d;
            if (r > g.r1) {
                r = g.r0;
                c++;
            }
            if (r < g.r0) {
                r = g.r1;
                c--;
            }
        }
        if (r > g.r1 || c > g.c1) {
            r = g.r0;
            c = g.c0;
        }
        if (r < g.r0 || c < g.c0) {
            r = g.r1;
            c = g.c1;
        }
        struct area j = join_or(w, r, c);
        if (!shut(r, c) && j.r0 == r && j.c0 == c) break;
    }
    hold_sel(g, r, c);
    reveal = true;
}

static struct area region(int r, int c) {  // the block of filled cells around a cell
    struct ws *w = W;
    struct area g = join_or(w, r, c);
    for (bool more = true; more;) {
        more = false;
#define ANY(R0, C0, R1, C1)                                                                   \
    ({                                                                                        \
        bool _a = false;                                                                      \
        for (int _r = MAX(0, R0); _r <= MIN(R1, w->nrow - 1) && !_a; _r++)                    \
            for (int _c = MAX(0, C0); _c <= MIN(C1, w->maxc) && !_a; _c++) _a = full(_r, _c); \
        _a;                                                                                   \
    })
        if (g.r0 > 0 && ANY(g.r0 - 1, g.c0 - 1, g.r0 - 1, g.c1 + 1)) {
            g.r0--;
            more = true;
        }
        if (ANY(g.r1 + 1, g.c0 - 1, g.r1 + 1, g.c1 + 1)) {
            g.r1++;
            more = true;
        }
        if (g.c0 > 0 && ANY(g.r0 - 1, g.c0 - 1, g.r1 + 1, g.c0 - 1)) {
            g.c0--;
            more = true;
        }
        if (ANY(g.r0 - 1, g.c1 + 1, g.r1 + 1, g.c1 + 1)) {
            g.c1++;
            more = true;
        }
    }
    return g;
}

static struct area work_area(void) { return many() ? area_clip(W, sel()) : region(W->cr, W->cc); }

// ---- changing the look --------------------------------------------------------------------------
static const void *grp;
static u32 grp_id;

// many small changes of one thing are undone together
static void begin(const void *what) {
    if (what && grp == what && grp_id == b->id) return;
    bk_begin(b);
    grp = what;
    grp_id = b->id;
}

static struct xf now_xf(void) { return b->xf[xf_at(W, W->cr, W->cc)]; }

static void look(int what, struct xf x, int fl) {
    begin(NULL);
    area_look(b, b->cur, sel(), what, x, fl);
}

static void set_fmt(const char *code) {
    struct xf x = now_xf();
    x.fmt = fmt_id(b, code);
    look(XF_FMT, x, 0);
}

static void flip(int f) {
    struct xf x = now_xf();
    x.fl ^= f;
    look(XF_FL, x, f);
}

static const char *money_fmt(void) {
    static char f[60];
    if (!strcmp(money, "€")) snprintf(f, sizeof(f), "#,##0.00 \"€\"");
    else snprintf(f, sizeof(f), "\"%s\"#,##0.00;-\"%s\"#,##0.00", money, money);
    return f;
}

static void decimals(int d) {
    struct xf x = now_xf();
    char o[120];
    const char *f = b->fmt[x.fmt];
    if (!strcasecmp(f, "General")) {
        struct val v = bk_val(b, b->cur, W->cr, W->cc);
        int have = 0;
        if (v.t == V_NUM) {
            const char *s = num_str(v.n), *p = strchr(s, '.');
            have = p && !strchr(s, 'e') ? strlen(p + 1) : 0;
        }
        have = CLAMP(have + d, 0, 12);
        snprintf(o, sizeof(o), "0%s%.*s", have ? "." : "", have, "000000000000");
        set_fmt(o);
        return;
    }
    if (fmt_date(f) || !strcmp(f, "@")) return;
    int n = 0;
    for (const char *p = f; *p && n < 100;) {
        if (*p == '"') {
            do o[n++] = *p++;
            while (*p && *p != '"' && n < 100);
            if (*p) o[n++] = *p++;
            continue;
        }
        if (*p != '0') {
            o[n++] = *p++;
            continue;
        }
        while (*p == '0') o[n++] = *p++;
        int k = 0;
        if (*p == '.') {
            p++;
            while (*p == '0' || *p == '#') {
                p++;
                k++;
            }
        }
        k = CLAMP(k + d, 0, 12);
        if (k) o[n++] = '.';
        while (k-- && n < 110) o[n++] = '0';
        while (*p == '0') p++;
        if (*p == 'E' || *p == 'e')
            while (*p && *p != ';') o[n++] = *p++;
    }
    o[n] = 0;
    set_fmt(o);
}

static void join_cells(void) {
    struct area g = sel();
    bool on = !join_at(W, W->cr, W->cc);
    if (on && !many()) {
        say("Select the cells to join first", true);
        return;
    }
    if (whole_c(g) || whole_r(g)) {
        say("Whole rows and columns cannot be joined", true);
        return;
    }
    int n = 0;
    struct area u = area_clip(W, g);
    EACH(r, c, u) n += full(r, c);
    begin(NULL);
    area_join(b, b->cur, g, on);
    if (on) {
        struct xf x = b->xf[xf_at(W, g.r0, g.c0)];
        x.align = CA_CENTER;
        area_look(b, b->cur, one(g.r0, g.c0), XF_ALIGN, x, 0);
        W->cr = W->ar = g.r0;
        W->cc = W->ac = g.c0;
        if (n > 1) say("Joined cells keep the first value only", false);
    }
}

static struct chart *own_chart(int i) {
    struct ws *w = own_ws(b, b->cur);
    struct chart *k = w->ch[i];
    if (k->ref > 1) {
        k->ref--;
        w->ch[i] = k = chart_copy(k);
    }
    return k;
}

static struct wcol *own_col(int c) {
    struct ws *w = own_ws(b, b->cur);
    if (c >= w->ncol) {
        w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
        memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
        w->ncol = c + 1;
    }
    return &w->col[c];
}

// ---- typing into a cell -------------------------------------------------------------------------
static bool is_formula(void) { return *E.t == '=' && E.t[1] != 0; }

static void ed_put(const char *s, int n) {
    int a = MIN(E.cur, E.sel), z = MAX(E.cur, E.sel), l = strlen(E.t);
    if (n < 0) n = strlen(s);
    n = MIN(n, (int)sizeof(E.t) - 1 - (l - (z - a)));
    while (n > 0 && s[n] && (s[n] & 0xC0) == 0x80) n--;
    memmove(E.t + a + n, E.t + z, l - z + 1);
    memcpy(E.t + a, s, n);
    E.cur = E.sel = a + n;
    E.point = false;
    E.pick = 0;
    E.chosen = false;
    E.blink = now_s();
}

static void ed_start(const char *text, bool bar) {
    if (E.on) return;
    struct ws *w = W;
    memset(&E, 0, offsetof(typeof(E), t));
    E.on = true;
    E.bar = bar;
    E.quick = text != NULL;
    E.r = w->cr;
    E.c = w->cc;
    E.sh = b->cur;
    E.sx = E.bx = 0;
    E.pick = 0;
    E.blink = now_s();
    if (text) snprintf(E.t, sizeof(E.t), "%s", text);
    else {
        char *s = cell_source(b, b->cur, E.r, E.c);
        snprintf(E.t, sizeof(E.t), "%s", s);
        free(s);
    }
    E.cur = E.sel = strlen(E.t);
    if (many()) hold_sel(sel(), w->cr, w->cc);
    else {
        w->ar = w->cr;
        w->ac = w->cc;
    }
    reveal = true;
    picked_chart = -1;
    if (side == SIDE_CHART) side = SIDE_NONE;
}

static void ed_stop(void) {
    E.on = false;
    b->cur = MIN(E.sh, b->ns - 1);
    O->take_focus = true;
}

static bool ed_done(bool all) {  // false: the formula is wrong
    if (!E.on) return true;
    char *was = cell_source(b, E.sh, E.r, E.c), err[200] = "";
    bool same = !strcmp(was, E.t);
    free(was);
    if (same && !all) {
        ed_stop();
        return true;
    }
    if (is_formula() && strcmp(b->fmt[b->xf[xf_at(b->s[E.sh], E.r, E.c)].fmt], "@")) {
        char t[sizeof(E.t) + 16];
        strcpy(t, E.t + 1);
        bool ok = false;
        for (int i = 0; i < 8 && !(ok = fm_ok(t, i ? NULL : err, i ? 0 : sizeof(err))); i++) strcat(t, ")");
        if (!ok) {
            fm_ok(E.t + 1, err, sizeof(err));
            say(*err ? err : "This formula cannot be read", true);
            O->take_focus = true;
            return false;
        }
    }
    b->cur = E.sh;
    begin(NULL);
    struct area g = sel();
    if (!all || !many()) g = one(E.r, E.c);
    struct area u = area_clip(W, g);
    if (g.r1 - g.r0 > 100000) g.r1 = MAX(u.r1, g.r0);
    if (g.c1 - g.c0 > 1000) g.c1 = MAX(u.c1, g.c0);
    EACH(r, c, g) {
        struct shift s = { .kind = SH_COPY, .dr = r - E.r, .dc = c - E.c };
        char *m = is_formula() ? fm_shift(E.t + 1, &s) : NULL;
        cell_type(b, b->cur, r, c, m ? sfmt("=%.7900s", m) : E.t);
        free(m);
        if (strchr(E.t, '\n')) {
            struct xf x = b->xf[xf_at(W, r, c)];
            if (!x.wrap) {
                x.wrap = 1;
                area_look(b, b->cur, one(r, c), XF_WRAP, x, 0);
            }
        }
    }
    if (W->nflt) filter_run(b, b->cur);
    ed_stop();
    return true;
}

static bool ref_spot(void) {  // a reference fits in front of the cursor
    if (!E.on || *E.t != '=' || E.cur != E.sel) return false;
    if (E.point) return true;
    bool q = false;
    for (int i = 0; i < E.cur; i++)
        if (E.t[i] == '"') q = !q;
    if (q) return false;
    int i = E.cur;
    while (i > 1 && E.t[i - 1] == ' ') i--;
    char n = E.t[E.cur];
    return strchr("=(,+-*/^&<>:;%", E.t[i - 1]) &&
        !(isalnum((u8)n) || n == '$' || n == '_' || n == '(' || n == '\'' || n == '"');
}

static void point_to(int r, int c, int r1, int c1) {
    E.pr = r;
    E.pc = c;
    E.qr = r1;
    E.qc = c1;
    struct str o = { 0 };
    if (b->cur != E.sh) put_sheet(&o, W->name);
    struct area g = wide(W, span(r, c, r1, c1));
    put(&o, area_name(g), -1);
    int l = strlen(E.t), a = E.point ? E.pa : E.cur, z = E.point ? E.pb : E.cur;
    if (l - (z - a) + o.n < sizeof(E.t) - 1) {
        memmove(E.t + a + o.n, E.t + z, l - z + 1);
        memcpy(E.t + a, o.b, o.n);
        E.pa = a;
        E.pb = a + o.n;
        E.cur = E.sel = E.pb;
        E.point = true;
    }
    free(o.b);
    E.blink = now_s();
    E.pick = 0;
    E.chosen = false;
}

static void lock_ref(void) {  // F4: A1, $A$1, A$1, $A1
    if (*E.t != '=') return;
    struct tok t;
    int at = 1;
    for (;;) {
        int e = fm_tok(E.t, at, &t);
        if (t.t == TK_END || t.t == TK_BAD) return;
        if (t.t == TK_REF && t.a <= E.cur && t.b >= E.cur) break;
        at = e;
    }
    static const u8 N[4] = { 3, 1, 2, 0 };
    int old = t.abs & 3, k = old == 0 ? 0 : old == 3 ? 1 : old == 1 ? 2 : 3;
    int m = N[k];
    char o[200], x[8];
    int n = t.shn ? snprintf(o, sizeof(o), "%.*s!", MIN(t.shn, 150), E.t + t.sha) : 0;
    bool cols = whole_c(t.g), rows = whole_r(t.g);
    for (int i = 0; i < (t.range ? 2 : 1); i++) {
        if (i) n += snprintf(o + n, sizeof(o) - n, ":");
        col_name(x, i ? t.g.c1 : t.g.c0);
        if (!rows) n += snprintf(o + n, sizeof(o) - n, "%s%s", m & 2 ? "$" : "", x);
        if (!cols) n += snprintf(o + n, sizeof(o) - n, "%s%d", m & 1 ? "$" : "", (i ? t.g.r1 : t.g.r0) + 1);
    }
    E.sel = t.a;
    E.cur = t.b;
    bool p = E.point;
    ed_put(o, n);
    if (p) {
        E.point = true;
        E.pa = t.a;
        E.pb = t.a + n;
    }
}

// The word at the cursor and the functions and names that begin with it
struct hint {
    char w[40];
    int a, n;
    const char *name[60], *args[60], *about[60];
};

static void hints(struct hint *h) {
    memset(h, 0, sizeof(*h));
    if (!E.on || *E.t != '=' || E.cur != E.sel || E.point) return;
    int a = E.cur;
    while (a > 1 && (isalnum((u8)E.t[a - 1]) || strchr("_.", E.t[a - 1]) || (u8)E.t[a - 1] >= 0x80)) a--;
    int n = E.cur - a;
    if (!n || n > 38 || isdigit((u8)E.t[a]) || E.t[a - 1] == '$' || E.t[a - 1] == '!' || E.t[a - 1] == '\'' ||
        isalnum((u8)E.t[E.cur]))
        return;
    bool q = false;
    for (int i = 0; i < a; i++)
        if (E.t[i] == '"') q = !q;
    if (q) return;
    snprintf(h->w, sizeof(h->w), "%.*s", n, E.t + a);
    h->a = a;
    const struct func *f;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < b->nnm && !pass && h->n < 60; i++)
            if (!strncasecmp(b->nm[i].name, h->w, n)) {
                h->name[h->n] = b->nm[i].name;
                h->args[h->n] = NULL;
                h->about[h->n++] = b->nm[i].f->src;
            }
        for (int i = 0; (f = func_at(i)) && h->n < 60 && pass; i++)
            if (!strncasecmp(f->name, h->w, n)) {
                h->name[h->n] = f->name;
                h->args[h->n] = f->args;
                h->about[h->n++] = f->about;
            }
    }
    // SUM before SUBSTITUTE
    for (int i = 1; i < h->n; i++)
        for (int j = i; j > 0 && strlen(h->name[j]) < strlen(h->name[j - 1]) && h->args[j] && h->args[j - 1]; j--) {
            const char *x = h->name[j], *y = h->args[j], *z = h->about[j];
            h->name[j] = h->name[j - 1];
            h->args[j] = h->args[j - 1];
            h->about[j] = h->about[j - 1];
            h->name[j - 1] = x;
            h->args[j - 1] = y;
            h->about[j - 1] = z;
        }
}

static void take_hint(const struct hint *h) {
    if (!h->n) return;
    int k = CLAMP(E.pick, 0, h->n - 1);
    E.sel = h->a;
    bool fn = h->args[k];
    char t[80];
    snprintf(t, sizeof(t), "%s%s", h->name[k], fn && E.t[E.cur] != '(' ? "(" : "");
    ed_put(t, -1);
    if (fn && !*h->args[k]) { ed_put(")", 1); }
}

static int ed_word(int i, int d) {
    if (d < 0) {
        while (i > 0 && !isalnum((u8)E.t[i - 1]) && (u8)E.t[i - 1] < 0x80) i--;
        while (i > 0 && (isalnum((u8)E.t[i - 1]) || (u8)E.t[i - 1] >= 0x80)) i--;
    } else {
        while (E.t[i] && !isalnum((u8)E.t[i]) && (u8)E.t[i] < 0x80) i++;
        while (E.t[i] && (isalnum((u8)E.t[i]) || (u8)E.t[i] >= 0x80)) i++;
    }
    return i;
}

static void autosum(const char *fn);

static bool ed_key(struct ui *u) {  // true: used
    int k = u->key;
    bool sh = u->mods & M_SHIFT, ctl = u->mods & M_CTRL, alt = u->mods & M_ALT;
    u32 ch = u->ch;
    int a = MIN(E.cur, E.sel), z = MAX(E.cur, E.sel), n = strlen(E.t), old = E.cur;
    struct hint h;
    u32 cp;
    int dr = k == KEY_DOWN ? 1 : k == KEY_UP ? -1 : 0, dc = k == KEY_RIGHT ? 1 : k == KEY_LEFT ? -1 : 0;
    u->key_used = true;
    hints(&h);
    if (k == KEY_ESC) {
        if (h.n && !E.quick && E.chosen) {
            E.chosen = false;
            return true;
        }
        ed_stop();
        return true;
    }
    if (h.n && (dr || k == KEY_TAB) && !sh && !ctl) {
        if (dr) {
            E.pick = (E.pick + (E.chosen ? dr : dr > 0 ? 0 : -1) + h.n) % h.n;
            E.chosen = true;
        } else take_hint(&h);
        E.blink = u->t;
        return true;
    }
    if (h.n && E.chosen && (k == KEY_ENTER || k == KEY_KPENTER)) {
        take_hint(&h);
        return true;
    }
    if ((k == KEY_ENTER || k == KEY_KPENTER) && alt) {
        ed_put("\n", 1);
        return true;
    }
    if (k == KEY_ENTER || k == KEY_KPENTER) {
        int c = tab_c;
        bool in = many();
        if (ed_done(ctl) && !ctl) {
            if (in && many()) next_in(sh ? -1 : 1, false);
            else {
                if (c >= 0) { W->cc = W->ac = c; }
                step(sh ? -1 : 1, 0, false, false);
            }
        }
        return true;
    }
    if (k == KEY_TAB) {
        int c = tab_c >= 0 ? tab_c : E.c;
        if (ed_done(false)) {
            if (many()) next_in(sh ? -1 : 1, true);
            else {
                step(0, sh ? -1 : 1, false, false);
                tab_c = c;
            }
        }
        return true;
    }
    if (k == KEY_F2) {
        E.quick = !E.quick;
        E.point = false;
        return true;
    }
    if (k == KEY_F4) {
        lock_ref();
        return true;
    }
    if ((dr || dc) && (E.quick || E.point) && ref_spot()) {
        if (!E.point) {
            E.pr = E.qr = b->cur == E.sh ? E.r : 0;
            E.pc = E.qc = b->cur == E.sh ? E.c : 0;
        }
        int r = E.qr, c = E.qc;
        if (ctl) {
            struct ws *w = W;
            int s[4] = { w->cr, w->cc, w->ar, w->ac };
            w->cr = w->ar = r;
            w->cc = w->ac = c;
            step(dr, dc, false, true);
            r = w->cr;
            c = w->cc;
            w->cr = s[0];
            w->cc = s[1];
            w->ar = s[2];
            w->ac = s[3];
        } else {
            pos_ready(b, b->cur);
            do {
                r += dr;
                c += dc;
            } while (r > 0 && c > 0 && r < MAXROW - 1 && c < MAXCOL - 1 && shut(r, c));
        }
        r = CLAMP(r, 0, MAXROW - 1);
        c = CLAMP(c, 0, MAXCOL - 1);
        point_to(sh ? E.pr : r, sh ? E.pc : c, r, c);
        reveal = true;
        return true;
    }
    if ((dr || dc) && E.quick) {
        if (ed_done(false)) step(dr, dc, false, false);
        return true;
    }
    if (ctl && ch && ch < 128) switch (tolower(ch)) {
        case 'a':
            E.sel = 0;
            E.cur = n;
            return true;
        case 'c':
        case 'x':
            if (a != z) clipboard_set(E.t + a, z - a);
            if (tolower(ch) == 'x' && a != z) ed_put("", 0);
            return true;
        case 'v': {
            char *t = strdup(clipboard_text());
            int l = strlen(t);
            while (l && (t[l - 1] == '\n' || t[l - 1] == '\r')) t[--l] = 0;
            for (char *q = t; *q; q++)
                if (*q == '\t' || *q == '\r') *q = ' ';
            ed_put(t, l);
            free(t);
            return true;
        }
        case 'z':
        case 'y': return true;
        }
    switch (k) {
    case KEY_LEFT: E.cur = !sh && a != z ? a : ctl ? ed_word(E.cur, -1) : utf8_prev(E.t, E.cur); break;
    case KEY_RIGHT:
        E.cur = !sh && a != z ? z : ctl ? ed_word(E.cur, 1) : E.cur + (E.t[E.cur] ? utf8_get(E.t + E.cur, &cp) : 0);
        break;
    case KEY_HOME:
        if (!ctl)
            while (E.cur && E.t[E.cur - 1] != '\n') E.cur--;
        else E.cur = 0;
        break;
    case KEY_END:
        if (!ctl)
            while (E.t[E.cur] && E.t[E.cur] != '\n') E.cur++;
        else E.cur = n;
        break;
    case KEY_UP: {
        int s = E.cur;
        while (s && E.t[s - 1] != '\n') s--;
        if (!s) {
            E.cur = 0;
            break;
        }
        int p = s - 1;
        while (p && E.t[p - 1] != '\n') p--;
        E.cur = MIN(p + E.cur - s, s - 1);
        while (E.cur && (E.t[E.cur] & 0xC0) == 0x80) E.cur--;
        break;
    }
    case KEY_DOWN: {
        int s = E.cur, e = E.cur;
        while (s && E.t[s - 1] != '\n') s--;
        while (E.t[e] && E.t[e] != '\n') e++;
        if (!E.t[e]) {
            E.cur = n;
            break;
        }
        int f = e + 1;
        while (E.t[f] && E.t[f] != '\n') f++;
        E.cur = MIN(e + 1 + E.cur - s, f);
        while (E.cur && (E.t[E.cur] & 0xC0) == 0x80) E.cur--;
        break;
    }
    case KEY_BACKSPACE:
        if (a == z) { E.sel = ctl ? ed_word(E.cur, -1) : utf8_prev(E.t, E.cur); }
        ed_put("", 0);
        return true;
    case KEY_DELETE:
        if (a == z) E.sel = ctl ? ed_word(E.cur, 1) : E.cur + (E.t[E.cur] ? utf8_get(E.t + E.cur, &cp) : 0);
        ed_put("", 0);
        return true;
    default:
        if (ch >= 32 && ch != 127 && !ctl && !alt && !(u->mods & M_SUPER)) {
            char s[8];
            s[utf8_put(s, ch)] = 0;
            ed_put(s, -1);
            return true;
        }
        u->key_used = false;
        return false;
    }
    if (!sh) E.sel = E.cur;
    if (E.cur != old || a != z) E.point = false;
    E.blink = u->t;
    E.pick = 0;
    E.chosen = false;
    return true;
}

struct refs {
    int n;
    struct {
        int a, b, sh;
        struct area g;
        color col;
    } r[24];
};

static void refs_in(struct refs *o) {
    o->n = 0;
    if (!E.on || !is_formula()) return;
    struct tok t;
    int at = 1;
    for (int g = 0; g < 2000; g++) {
        int e = fm_tok(E.t, at, &t);
        if (t.t == TK_END) break;
        at = MAX(e, at + 1);
        if (t.t != TK_REF || o->n >= 24) continue;
        int s = t.shn ? -2 : E.sh;
        if (t.shn)
            for (int i = 0; i < b->ns; i++) {
                struct str q = { 0 };
                put_sheet(&q, b->s[i]->name);
                if (q.n == t.shn + 1 && !strncasecmp(q.b, E.t + t.sha, t.shn)) s = i;
                free(q.b);
            }
        int i = 0;
        while (i < o->n && !(o->r[i].sh == s && same_area(o->r[i].g, t.g))) i++;
        color c = i < o->n ? o->r[i].col : chart_colors[0][o->n % 8];
        o->r[o->n].a = t.a;
        o->r[o->n].b = t.b;
        o->r[o->n].sh = s;
        o->r[o->n].g = t.g;
        o->r[o->n++].col = c;
    }
}

// Draws the text that is being typed. flat: line breaks are shown as a sign (formula bar)
static float ed_x(int f, float s, int from, int to, bool flat) {
    float x = 0;
    for (int i = from; i < to;) {
        int n = 0;
        while (i + n < to && E.t[i + n] != '\n') n++;
        x += text_wn(f, s, E.t + i, n);
        i += n;
        if (i < to) {
            if (flat) x += text_w(f, s, " ↵ ");
            i++;
        }
    }
    return x;
}

static void ed_draw(
    struct ui *u, struct rect r, int f, float s, bool flat, bool caret, float *scroll, color ink, bool dark) {
    struct refs q;
    refs_in(&q);
    float lh = line_h(f, s);
    int cs = 0, lines = 1;
    for (int i = 0; E.t[i] && !flat; i++)
        if (E.t[i] == '\n') {
            lines++;
            if (i < E.cur) cs = i + 1;
        }
    float cx = ed_x(f, s, cs, E.cur, flat), room = r.w - 6;
    if (caret) {
        if (cx - *scroll > room - 2) *scroll = cx - room + 2 + MIN(40, room / 3);
        if (cx - *scroll < 0) *scroll = MAX(0, cx - MIN(40, room / 3));
    }
    struct box o = clip_to(u->c, r);
    float x0 = r.x + 3 - *scroll, y = flat ? r.y + (r.h - lh) / 2 : r.y + 1.5f;
    int a = MIN(E.cur, E.sel), z = MAX(E.cur, E.sel), at = 0;
    for (int l = 0; l < lines; l++) {
        int e = at;
        while (E.t[e] && (flat || E.t[e] != '\n')) e++;
        if (caret && a != z && z >= at && a <= e) {
            float sx = ed_x(f, s, at, MAX(a, at), flat), ex = ed_x(f, s, at, MIN(z, e), flat);
            fill(u->c, R(x0 + sx, y, ex - sx, lh), alpha(T.accent, 0.3f));
        }
        for (int i = at; i < e;) {
            int n = e - i, k = 0;
            color c = ink;
            for (; k < q.n; k++)
                if (q.r[k].a <= i && q.r[k].b > i) {
                    n = MIN(e, q.r[k].b) - i;
                    c = dark ? mix(q.r[k].col, RGB(0xFFFFFF), 0.25f) : mix(q.r[k].col, RGB(0), 0.15f);
                    break;
                } else if (q.r[k].a > i) {
                    n = MIN(e, q.r[k].a) - i;
                    break;
                }
            if (flat) {
                int m = 0;
                while (m < n && E.t[i + m] != '\n') m++;
                if (!m) {
                    text(u->c, f, s, x0 + ed_x(f, s, at, i, flat), y, " ↵ ", T.faint);
                    i++;
                    continue;
                }
                n = m;
            }
            text_n(u->c, f, s, x0 + ed_x(f, s, at, i, flat), y, E.t + i, n, c);
            i += n;
        }
        if (caret && E.cur >= at && E.cur <= e) {
            double t = fmod(u->t - E.blink, 1.06);
            if ((t < 0.53 && u->state & 1) || headless)
                fill(u->c, R(x0 + ed_x(f, s, at, E.cur, flat) - 0.5f, y, 1.6f, lh), dark ? T.accent : RGB(0x14171F));
            ui_wake(u, t < 0.53 ? 0.54 - t : 1.07 - t);
        }
        at = e + 1;
        y += lh;
    }
    u->c->clip = o;
}

static int ed_hit(struct rect r, int f, float s, bool flat, float scroll, float mx, float my) {
    int at = 0;
    if (!flat)
        for (int l = (int)((my - r.y - 1.5f) / line_h(f, s)); l > 0; l--) {
            char *p = strchr(E.t + at, '\n');
            if (!p) break;
            at = p + 1 - E.t;
        }
    int e = at;
    while (E.t[e] && (flat || E.t[e] != '\n')) e++;
    float x = mx - r.x - 3 + scroll;
    int best = at;
    float bd = 1e9;
    for (int i = at; i <= e;) {
        float d = fabsf(ed_x(f, s, at, i, flat) - x);
        if (d < bd) {
            bd = d;
            best = i;
        }
        if (i == e) break;
        u32 cp;
        i += MAX(1, utf8_get(E.t + i, &cp));
    }
    return best;
}

static void ed_mouse(struct ui *u, struct rect r, int f, float s, bool flat, float scroll, int h) {
    if (!(h & (H_PRESS | H_DOWN | H_DBL))) return;
    int at = ed_hit(r, f, s, flat, scroll, u->mx, u->my);
    if (h & H_DBL) {
        E.sel = ed_word(at, -1);
        E.cur = ed_word(at, 1);
    } else if (h & H_PRESS) {
        E.cur = at;
        if (!(u->mods & M_SHIFT)) E.sel = at;
    } else if (hypotf(u->mx - u->press_x, u->my - u->press_y) > 3) E.cur = at;
    E.point = false;
    E.quick = false;
    E.blink = u->t;
    E.chosen = false;
}

// ---- copying ------------------------------------------------------------------------------------
static void forget_copy(void) {
    if (K.w) ws_free(K.w);
    free(K.text);
    memset(&K, 0, sizeof(K));
}

static void copy_cells(bool cut) {
    struct area g = sel(), u = area_clip(W, g);
    if (whole_c(g)) u.r1 = MAX(u.r1, 0);
    if ((u.r1 - u.r0 + 1.0) * (u.c1 - u.c0 + 1) > 3e6) {
        say("This is too much to copy at once", true);
        return;
    }
    forget_copy();
    struct area t = g;
    if (whole_c(g)) t.r1 = MAX(u.r1, 0);
    if (whole_r(g)) t.c1 = MAX(u.c1, 0);
    if (t.r1 - t.r0 > 200000) t.r1 = MAX(u.r1, t.r0);
    struct str o = { 0 };
    csv_write(b, b->cur, t, '\t', &o, true);
    clipboard_set(o.b, o.n);
    K.text = o.b;
    K.w = W;
    K.w->ref++;
    K.g = g;
    K.cut = cut;
    K.gen = b->gen;
    K.id = b->id;
    K.sh = b->cur;
}

static void paste_cells(int what) {
    const char *t = clipboard_text();
    struct area g = sel();
    int r = g.r0, c = g.c0;
    if (K.w && K.text && strcmp(t, K.text)) forget_copy();
    if (!K.w) {
        if (!*t) return;
        begin(NULL);
        struct area to;
        char *s = strdup(t);
        int l = strlen(s);
        while (l && (s[l - 1] == '\n' || s[l - 1] == '\r')) l--;
        csv_read(b, b->cur, r, c, s, l, '\t', &to);
        free(s);
        if (W->nflt) filter_run(b, b->cur);
        pick_area(to);
        reveal = true;
        return;
    }
    if (K.cut && K.gen == b->gen && K.id == b->id && what == PA_ALL && K.sh < b->ns) {
        begin(NULL);
        struct area s = K.g;
        area_carry(b, b->cur, r, c, K.sh, s);
        struct area u = whole_c(s) || whole_r(s)
            ? one(r, c)
            : (struct area){ r, c, MIN(MAXROW - 1, r + s.r1 - s.r0), MIN(MAXCOL - 1, c + s.c1 - s.c0) };
        pick_area(u);
        forget_copy();
        reveal = true;
        return;
    }
    struct area s = K.g, u = area_clip(K.w, s);
    int h = s.r1 - s.r0 + 1, n = s.c1 - s.c0 + 1;
    if (whole_c(s)) {
        h = MAX(1, u.r1 + 1);
        r = 0;
    }
    if (whole_r(s)) {
        n = MAX(1, u.c1 + 1);
        c = 0;
    }
    if (what == PA_TURN) {
        int x = h;
        h = n;
        n = x;
        if (whole_c(K.g) || whole_r(K.g)) {
            s = u;
            if (s.r1 < s.r0 || s.c1 < s.c0) return;
        }
    }
    struct area now = area_clip(W, g);
    int H = whole_c(g) ? MAX(h, now.r1 + 1) : g.r1 - g.r0 + 1, N = whole_r(g) ? MAX(n, now.c1 + 1) : g.c1 - g.c0 + 1;
    int kr = H % h ? 1 : H / h, kc = N % n ? 1 : N / n;
    if ((double)kr * kc * h * n > 3e6) kr = kc = 1;
    struct area to = { r, c, MIN(MAXROW - 1, r + h * kr - 1), MIN(MAXCOL - 1, c + n * kc - 1) };
    begin(NULL);
    struct ws *src = K.w;
    src->ref++;
    for (int i = 0; i < kr; i++)
        for (int j = 0; j < kc; j++) area_paste(b, b->cur, r + i * h, c + j * n, src, s, what);
    ws_free(src);
    if (W->nflt) filter_run(b, b->cur);
    if (whole_c(s)) to.r1 = MAXROW - 1;
    if (whole_r(s)) to.c1 = MAXCOL - 1;
    pick_area(to);
    reveal = true;
    K.cut = false;
}

// rows of the table that are there twice: only the first one stays
static void drop_twins(struct area g, bool head) {
    if (g.r1 - g.r0 > 60000) g.r1 = g.r0 + 60000;
    int n = g.r1 - g.r0 + 1, at = g.r0 + head, gone = 0;
    if (n < 2) {
        say("Put the cursor into a table first", true);
        return;
    }
    u64 *seen = malloc(n * sizeof(*seen));
    int k = 0;
    begin(NULL);
    struct ws *src = W;
    src->ref++;
    for (int r = g.r0 + head; r <= g.r1; r++) {
        u64 h = 1469598103934665603ull;
        for (int c = g.c0; c <= g.c1; c++) {
            char s[1000];
            struct val v;
            color col;
            int m = cell_text(b, b->cur, r, c, s, sizeof(s), &col, &v);
            for (int i = 0; i < MIN(m, (int)sizeof(s) - 1); i++) h = (h ^ (u8)tolower((u8)s[i])) * 1099511628211ull;
            h = (h ^ 31) * 1099511628211ull;
        }
        bool twin = false;
        for (int i = 0; i < k && !twin; i++) twin = seen[i] == h;
        if (twin) {
            gone++;
            continue;
        }
        seen[k++] = h;
        if (at != r) area_paste(b, b->cur, at, g.c0, src, (struct area){ r, g.c0, r, g.c1 }, PA_ALL);
        at++;
    }
    if (gone) area_clear(b, b->cur, (struct area){ g.r1 - gone + 1, g.c0, g.r1, g.c1 }, true);
    ws_free(src);
    free(seen);
    say(gone ? sfmt("%d row%s that were there twice %s gone", gone, gone == 1 ? "" : "s", gone == 1 ? "is" : "are")
             : "No row is there twice",
        false);
}

// "a;b;c" in one cell becomes three cells side by side
static void split_cells(char by) {
    struct area g = area_clip(W, sel());
    int wide = 0;
    begin(NULL);
    for (int r = g.r0; r <= g.r1; r++) {
        char s[4000];
        struct val v;
        color col;
        int n = cell_text(b, b->cur, r, g.c0, s, sizeof(s), &col, &v), k = 0;
        s[CLAMP(n, 0, (int)sizeof(s) - 1)] = 0;
        if (!strchr(s, by)) continue;
        for (char *q = s; q && g.c0 + k < MAXCOL; k++) {
            char *z = strchr(q, by);
            if (z) *z++ = 0;
            while (*q == ' ') q++;
            cell_type(b, b->cur, r, g.c0 + k, q);
            q = z;
        }
        wide = MAX(wide, k);
    }
    if (wide) say(sfmt("Split into %d columns", wide), false);
    else say("This sign is not in the selected cells", true);
}

static void fill_down(bool right) {
    struct area g = area_clip(W, sel()), s = sel();
    if (!whole_c(s)) g.r1 = s.r1;
    if (!whole_r(s)) g.c1 = s.c1;
    if (right ? g.c1 <= g.c0 : g.r1 <= g.r0) {
        if (right ? !g.c0 : !g.r0) return;
        if (right) g.c0--;
        else g.r0--;
    }
    begin(NULL);
    struct ws *src = W;
    src->ref++;
    struct area from = right ? (struct area){ g.r0, g.c0, g.r1, g.c0 } : (struct area){ g.r0, g.c0, g.r0, g.c1 };
    if (right)
        for (int c = g.c0 + 1; c <= g.c1; c++) area_paste(b, b->cur, g.r0, c, src, from, PA_ALL);
    else
        for (int r = g.r0 + 1; r <= g.r1; r++) area_paste(b, b->cur, r, g.c0, src, from, PA_ALL);
    ws_free(src);
}

// ---- commands -----------------------------------------------------------------------------------
enum {
    X_NEW = 1,
    X_OPEN,
    X_SAVE,
    X_SAVEAS,
    X_PDF,
    X_HOME,
    X_FIND,
    X_FULL,
    X_UNDO,
    X_REDO,
    X_CUT,
    X_COPY,
    X_PASTE,
    X_VALUES,
    X_LOOK,
    X_TURN,
    X_CLEAR,
    X_CLEAR_LOOK,
    X_CLEAR_ALL,
    X_ROWS_IN,
    X_COLS_IN,
    X_ROWS_OUT,
    X_COLS_OUT,
    X_HIDE_R,
    X_HIDE_C,
    X_SHOW_R,
    X_SHOW_C,
    X_FIT_R,
    X_FIT_C,
    X_WIDTH,
    X_HEIGHT,
    X_SORT_UP,
    X_SORT_DOWN,
    X_SORT,
    X_FILTER,
    X_FREEZE,
    X_LINES,
    X_CHART,
    X_RULES,
    X_NAMES,
    X_FUNC,
    X_SUM,
    X_BOLD,
    X_ITALIC,
    X_UNDER,
    X_STRIKE,
    X_JOIN,
    X_WRAP,
    X_DATE,
    X_TIME,
    X_DOWN,
    X_RIGHT,
    X_FORMAT,
    X_ALL,
    X_COUNT_AGAIN,
    X_ZIN,
    X_ZOUT,
    X_Z100,
    X_TAB_NEW
};

static void set_zoom(float z) {
    W->zoom = clampf(z, 0.4f, 3);
    reveal = true;
}

static bool looks_head(struct area g) {
    if (g.r1 <= g.r0) return false;
    int t = 0, n = 0;
    for (int c = g.c0; c <= g.c1; c++) {
        struct val v = bk_val(b, b->cur, g.r0, c);
        t += v.t == V_TEXT;
        n += v.t != V_NONE;
    }
    if (!t || t < n) return false;
    bool bold = b->xf[xf_at(W, g.r0, g.c0)].fl & C_BOLD && !(b->xf[xf_at(W, g.r0 + 1, g.c0)].fl & C_BOLD);
    for (int c = g.c0; c <= g.c1; c++) {
        struct val v = bk_val(b, b->cur, g.r0 + 1, c);
        if (v.t != V_TEXT && v.t != V_NONE) return true;
    }
    return bold;
}

static void sort_quick(bool down) {
    struct area g = work_area();
    if (g.r1 <= g.r0) {
        say("There is nothing to sort here", true);
        return;
    }
    int by = W->cc;
    begin(NULL);
    if (!area_sort(b, b->cur, g, looks_head(g), &by, &down, 1)) {
        say("Cells that are joined cannot be sorted. Split them first.", true);
        return;
    }
    if (W->nflt) filter_run(b, b->cur);
}

static void filter_toggle(void) {
    bool on = W->filtering;
    struct area g = work_area();
    if (!on && g.r1 <= g.r0) {
        say("Put the cursor into a table with headings first", true);
        return;
    }
    begin(NULL);
    struct ws *w = own_ws(b, b->cur);
    for (int i = 0; i < w->nflt; i++) free(w->flt[i].hide);
    w->nflt = 0;
    w->filtering = !on;
    w->filter = g;
    if (on) w->filter.r1 = -1;
    w->filtering = true;
    filter_run(b, b->cur);
    w = W;
    w->filtering = !on;
    pos_dirty();
}

static void autosum(const char *fn) {
    if (E.on) return;
    struct ws *w = W;
    struct area g = sel();
    if (many()) {
        struct area u = area_clip(w, g);
        if (g.r1 > g.r0 || g.c1 > g.c0) {
            bool rows = g.r1 > g.r0;
            begin(NULL);
            int at = rows ? u.r1 + 1 : u.c1 + 1;
            bool own = rows ? !whole_c(g) && u.r1 < g.r1 : u.c1 < g.c1;
            if (own) at = rows ? g.r1 : g.c1;
            else if (rows ? at >= MAXROW : at >= MAXCOL) return;
            if (rows)
                for (int c = g.c0; c <= MAX(g.c0, u.c1); c++)
                    cell_type(b, b->cur, at, c,
                        sfmt("=%s(%s)", fn, area_name((struct area){ g.r0, c, own ? at - 1 : u.r1, c })));
            else
                cell_type(b, b->cur, g.r0, at,
                    sfmt("=%s(%s)", fn, area_name((struct area){ g.r0, g.c0, g.r0, own ? at - 1 : u.c1 })));
            reveal = true;
        }
        return;
    }
    int r = w->cr - 1, c = w->cc;
    while (r >= 0 && bk_val(b, b->cur, r, c).t == V_NUM) r--;
    struct area a = { r + 1, c, w->cr - 1, c };
    if (a.r1 < a.r0) {
        int k = w->cc - 1;
        while (k >= 0 && bk_val(b, b->cur, w->cr, k).t == V_NUM) k--;
        a = (struct area){ w->cr, k + 1, w->cr, w->cc - 1 };
    }
    char t[80];
    snprintf(t, sizeof(t), "=%s(", fn);
    ed_start(t, false);
    if (a.r1 >= a.r0 && a.c1 >= a.c0) {
        point_to(a.r0, a.c0, a.r1, a.c1);
        int p = E.pb;
        E.point = false;
        E.cur = E.sel = p;
        ed_put(")", 1);
        E.cur = E.sel = p;
        E.point = true;
        E.pb = p;
    }
}

static void add_chart(void) {
    struct area g = work_area();
    int n = 0;
    EACH(r, c, g) n += bk_val(b, b->cur, r, c).t == V_NUM;
    if (!n) {
        say("Select a table with numbers first", true);
        return;
    }
    begin(NULL);
    struct chart *k = chart_new(b, b->cur, g);
    pos_ready(b, b->cur);
    struct ws *w = own_ws(b, b->cur);
    float z = w->zoom * 4 / 3;
    double x0 = col_x(w->fc) + w->sx, y0 = row_y(w->fr) + w->sy;
    k->x = col_x(g.c1 + 1) + 16;
    k->y = MAX(row_y(g.r0), y0) + 8;
    float vw = grid.w / z - col_x(w->fc) - 280 / z, vh = grid.h / z - row_y(w->fr);
    if (k->x + k->w > x0 + vw) k->x = MAX(x0 + 8, x0 + vw - k->w - 8);
    if (k->y + k->h > y0 + vh) k->y = MAX(y0 + 4, y0 + vh - k->h - 12);
    w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
    w->ch[w->nch++] = k;
    picked_chart = w->nch - 1;
    side = SIDE_CHART;
}

static void drop_chart(int i) {
    begin(NULL);
    struct ws *w = own_ws(b, b->cur);
    struct chart *k = w->ch[i];
    memmove(w->ch + i, w->ch + i + 1, (--w->nch - i) * sizeof(*w->ch));
    chart_drop(k);
    picked_chart = -1;
    side = SIDE_NONE;
}

static void ask(int what, const char *start, int tab) {
    ask_what = what;
    ask_tab = tab;
    snprintf(ask_buf, sizeof(ask_buf), "%s", start);
}

static int count_hits(int dir) {  // 0: from here, 1 next, -1 previous
    if (!*find) return 0;
    struct ws *w = W;
    int n = 0, fr = -1, fc = 0, lr = -1, lc = 0, nr = -1, nc = 0, pr = -1, pc = 0;
    char t[4096];
    for (int r = 0; r < w->nrow; r++) {
        const struct wrow *q = w->row[r];
        for (int i = 0; q && i < q->n; i++) {
            if (q->c[i].t == V_NONE) continue;
            int c = q->c[i].col;
            struct val v;
            cell_text(b, b->cur, r, c, t, sizeof(t), NULL, &v);
            bool hit = cased ? strstr(t, find) != NULL : has_text(t, find);
            if (!hit) {
                char *s = cell_source(b, b->cur, r, c);
                hit = cased ? strstr(s, find) != NULL : has_text(s, find);
                free(s);
            }
            if (!hit) continue;
            n++;
            if (fr < 0) {
                fr = r;
                fc = c;
            }
            lr = r;
            lc = c;
            bool before = r < w->cr || (r == w->cr && c < w->cc), here = r == w->cr && c == w->cc;
            if (before) {
                pr = r;
                pc = c;
            } else if ((!here || !dir) && nr < 0) {
                nr = r;
                nc = c;
            }
        }
    }
    if (n) {
        if (dir >= 0) {
            if (nr < 0) {
                nr = fr;
                nc = fc;
            }
            go(nr, nc, false);
        } else {
            if (pr < 0) {
                pr = lr;
                pc = lc;
            }
            go(pr, pc, false);
        }
    }
    return n;
}

static bool swap_text(int r, int c) {
    char *s = cell_source(b, b->cur, r, c);
    struct str o = { 0 };
    int l = strlen(find), n = 0;
    for (const char *p = s; *p;) {
        if (cased ? !strncmp(p, find, l) : !strncasecmp(p, find, l)) {
            put(&o, repl, -1);
            p += l;
            n++;
        } else put(&o, p++, 1);
    }
    if (n) cell_type(b, b->cur, r, c, o.b ? o.b : "");
    free(o.b);
    free(s);
    return n > 0;
}

static void hide_span(bool rows, bool on) {
    struct area g = sel();
    begin(NULL);
    struct ws *w = own_ws(b, b->cur);
    if (rows) {
        for (int r = g.r0; r <= MIN(g.r1, on ? g.r0 + 20000 : w->nrow - 1); r++)
            if (on || (r < w->nrow && w->row[r])) own_row(w, r)->hidden = on;
    } else
        for (int c = g.c0; c <= MIN(g.c1, on ? g.c0 + 2000 : w->ncol - 1); c++) own_col(c)->hidden = on;
    pos_dirty();
    if (on) {
        pos_ready(b, b->cur);
        if (rows) {
            int r = g.r1;
            do r++;
            while (r < MAXROW - 1 && shut(r, w->cc));
            go(r, w->cc, false);
        } else {
            int c = g.c1;
            do c++;
            while (c < MAXCOL - 1 && shut(w->cr, c));
            go(w->cr, c, false);
        }
    }
}

static void fit_span(bool rows) {
    struct area g = sel();
    begin(NULL);
    struct ws *w = own_ws(b, b->cur);
    if (rows) {
        for (int r = g.r0; r <= MIN(g.r1, w->nrow - 1); r++)
            if (w->row[r]) own_row(w, r)->h = 0;
    } else
        for (int c = g.c0; c <= MIN(g.c1, w->maxc); c++) {
            float x = text_width(b, b->cur, c);
            own_col(c)->w = x ? clampf(x, 14, 600) : 0;
        }
    pos_dirty();
}

static void do_it(struct ui *u, int x) {
    u->again = true;
    if (O->start && x != X_NEW && x != X_OPEN && x != X_FULL) return;
    if (E.on && x != X_UNDO && x != X_FULL && !ed_done(false)) return;
    struct area g = sel();
    struct ws *w = W;
    struct xf q = now_xf();
    time_t now = time(NULL);
    struct tm m;
    localtime_r(&now, &m);
    switch (x) {
    case X_NEW: of_new_window(); break;
    case X_OPEN: of_pick(PICK_OPEN, NULL, NULL); break;
    case X_SAVE: of_save(); break;
    case X_SAVEAS: of_pick(PICK_SAVE, NULL, NULL); break;
    case X_PDF: of_pick(PICK_EXPORT, NULL, NULL); break;
    case X_HOME: of_home(); break;
    case X_FULL: win_state(u->win, 3); break;
    case X_FIND:
        finding = true;
        u->focus = 0;
        matches = count_hits(0);
        break;
    case X_UNDO:
        if (E.on) {
            ed_stop();
            break;
        }
        if (bk_undo(b, false)) {
            reveal = true;
            grp = NULL;
        }
        picked_chart = -1;
        if (side == SIDE_CHART) side = SIDE_NONE;
        break;
    case X_REDO:
        if (bk_undo(b, true)) {
            reveal = true;
            grp = NULL;
        }
        picked_chart = -1;
        if (side == SIDE_CHART) side = SIDE_NONE;
        break;
    case X_CUT: copy_cells(true); break;
    case X_COPY: copy_cells(false); break;
    case X_PASTE: paste_cells(PA_ALL); break;
    case X_VALUES: paste_cells(PA_VALUES); break;
    case X_LOOK:
        if (K.w) paste_cells(PA_LOOK);
        break;
    case X_TURN:
        if (K.w) paste_cells(PA_TURN);
        break;
    case X_CLEAR:
        begin(NULL);
        area_clear(b, b->cur, g, false);
        if (W->nflt) filter_run(b, b->cur);
        break;
    case X_CLEAR_LOOK: look(XF_ALL, b->xf[0], 0); break;
    case X_CLEAR_ALL:
        begin(NULL);
        area_clear(b, b->cur, g, true);
        break;
    case X_ROWS_IN:
        if (g.r1 - g.r0 < 100000) {
            begin(NULL);
            rows_insert(b, b->cur, g.r0, g.r1 - g.r0 + 1);
        }
        break;
    case X_COLS_IN:
        if (g.c1 - g.c0 < 5000) {
            begin(NULL);
            cols_insert(b, b->cur, g.c0, g.c1 - g.c0 + 1);
        }
        break;
    case X_ROWS_OUT:
        if (whole_c(g)) {
            struct area c = area_used(w);
            g.r1 = MAX(c.r1, 0);
        }
        begin(NULL);
        rows_insert(b, b->cur, g.r0, -(g.r1 - g.r0 + 1));
        go(g.r0, w->cc, false);
        break;
    case X_COLS_OUT:
        if (whole_r(g)) {
            struct area c = area_used(w);
            g.c1 = MAX(c.c1, 0);
        }
        begin(NULL);
        cols_insert(b, b->cur, g.c0, -(g.c1 - g.c0 + 1));
        go(w->cr, g.c0, false);
        break;
    case X_HIDE_R: hide_span(true, true); break;
    case X_HIDE_C: hide_span(false, true); break;
    case X_SHOW_R: hide_span(true, false); break;
    case X_SHOW_C: hide_span(false, false); break;
    case X_FIT_R: fit_span(true); break;
    case X_FIT_C: fit_span(false); break;
    case X_WIDTH:
        ask(x, sfmt("%.4g", (g.c0 < w->ncol && w->col[g.c0].w > 0 ? w->col[g.c0].w : w->dw) / 28.3465), 0);
        break;
    case X_HEIGHT:
        pos_ready(b, b->cur);
        ask(x, sfmt("%.4g", (row_y(g.r0 + 1) - row_y(g.r0)) / 28.3465), 0);
        break;
    case X_SORT_UP: sort_quick(false); break;
    case X_SORT_DOWN: sort_quick(true); break;
    case X_SORT:
        g = work_area();
        if (g.r1 <= g.r0) {
            say("There is nothing to sort here", true);
            break;
        }
        SO.open = true;
        SO.g = g;
        SO.head = looks_head(g);
        SO.n = 1;
        SO.by[0] = CLAMP(w->cc - g.c0, 0, g.c1 - g.c0);
        SO.by[1] = SO.by[2] = 0;
        SO.down[0] = SO.down[1] = SO.down[2] = 0;
        pick_area(g);
        break;
    case X_FILTER: filter_toggle(); break;
    case X_FREEZE:
        begin(NULL);
        w = own_ws(b, b->cur);
        if (w->fr || w->fc) w->fr = w->fc = 0;
        else {
            w->fr = w->cr;
            w->fc = w->cc;
            if (!w->fr && !w->fc) { w->fr = 1; }
            pos_ready(b, b->cur);
            float z = w->zoom * 4 / 3;
            if (row_y(w->fr) * z > grid.h * 0.7f || col_x(w->fc) * z > grid.w * 0.7f) {
                w->fr = w->fc = 0;
                say("Too much to keep in view. Put the cursor nearer to the corner.", true);
            } else w->sx = w->sy = 0;
        }
        want_x = want_y = 0;
        reveal = true;
        break;
    case X_LINES:
        begin(NULL);
        w = own_ws(b, b->cur);
        w->nolines = !w->nolines;
        break;
    case X_CHART: add_chart(); break;
    case X_RULES:
        side = side == SIDE_RULES ? SIDE_NONE : SIDE_RULES;
        picked_chart = -1;
        break;
    case X_NAMES: names_open = true; break;
    case X_FUNC:
        DL.open = true;
        DL.fmt = false;
        *DL.q = 0;
        DL.sel = 0;
        DL.sc = (struct scroll){ 0 };
        u->focus = 0;
        break;
    case X_FORMAT:
        DL.open = DL.fmt = true;
        snprintf(DL.code, sizeof(DL.code), "%s", b->fmt[q.fmt]);
        u->focus = 0;
        break;
    case X_SUM: autosum("SUM"); break;
    case X_BOLD: flip(C_BOLD); break;
    case X_ITALIC: flip(C_ITALIC); break;
    case X_UNDER: flip(C_UNDER); break;
    case X_STRIKE: flip(C_STRIKE); break;
    case X_JOIN: join_cells(); break;
    case X_WRAP:
        q.wrap = !q.wrap;
        look(XF_WRAP, q, 0);
        break;
    case X_DATE:
        ed_start(month_first ? sfmt("%02d/%02d/%d", m.tm_mon + 1, m.tm_mday, m.tm_year + 1900)
                             : sfmt("%02d/%02d/%d", m.tm_mday, m.tm_mon + 1, m.tm_year + 1900),
            false);
        break;
    case X_TIME: ed_start(sfmt("%d:%02d", m.tm_hour, m.tm_min), false); break;
    case X_DOWN: fill_down(false); break;
    case X_RIGHT: fill_down(true); break;
    case X_ALL: {
        struct area r = region(w->cr, w->cc);
        if (same_area(r, g) || (r.r0 == r.r1 && r.c0 == r.c1)) r = (struct area){ 0, 0, MAXROW - 1, MAXCOL - 1 };
        int cr = w->cr, cc = w->cc;
        w->ar = r.r1;
        w->ac = r.c1;
        w->cr = r.r0;
        w->cc = r.c0;
        (void)cr;
        (void)cc;
        break;
    }
    case X_COUNT_AGAIN: bk_touch(b); break;
    case X_ZIN: set_zoom(w->zoom * 1.1f); break;
    case X_ZOUT: set_zoom(w->zoom / 1.1f); break;
    case X_Z100: set_zoom(1); break;
    case X_TAB_NEW:
        begin(NULL);
        ws_new(b, NULL, b->cur + 1);
        b->cur++;
        reveal = true;
        break;
    }
    if (x != X_FIND && x != X_FUNC && x != X_FORMAT) O->take_focus = true;
}

// ---- templates ----------------------------------------------------------------------------------
// One line per thing. "A1 text", "~A1:B2 look", "|A width", "_A1:B2" joined, "^r c" frozen, "@A1:B2 kind x y w h title"
// chart, "%A1:B2 colour" bars, "#" no lines
static const struct tmpl {
    const char *name, *text;
} TMPL[] = {
    { "Blank", "" },
    { "Budget",
        "A1\tMonthly budget\nA3\tIncome\nB3\tPlan\nC3\tReal\nD3\tDifference\nA4\tSalary\nB4\t2800\nC4\t2800\nA5\tOther income\nB5\t200\nC5\t260\nA6\tTotal\nA8\tSpending\nB8\tPlan\nC8\tReal\nD8\tDifference\nA9\tRent\nB9\t950\nC9\t950\nA10\tFood\nB10\t420\nC10\t465\nA11\tTransport\nB11\t120\nC11\t98\nA12\tInsurance\nB12\t140\nC12\t140\nA13\tPhone and internet\nB13\t45\nC13\t45\nA14\tFree time\nB14\t200\nC14\t245\nA15\tSavings\nB15\t400\nC15\t400\nA16\tTotal\nA18\tLeft over\n"
        "B6\t=SUM(B4:B5)\nC6\t=SUM(C4:C5)\nB16\t=SUM(B9:B15)\nC16\t=SUM(C9:C15)\nB18\t=B6-B16\nC18\t=C6-C16\nD4\t=C4-B4\nD5\t=C5-B5\nD6\t=C6-B6\nD9\t=B9-C9\nD10\t=B10-C10\nD11\t=B11-C11\nD12\t=B12-C12\nD13\t=B13-C13\nD14\t=B14-C14\nD15\t=B15-C15\nD16\t=B16-C16\n~A1\tb z=20 c=0F766E\n~A3:D3\tb c=FFFFFF g=0F766E\n~A8:D8\tb c=FFFFFF g=0F766E\n~B3:D3\ta=r\n~B8:D8\ta=r\n~A6:D6\tb g=D5F0EA\n~A16:D16\tb g=D5F0EA\n~A18:D18\tb z=13 t=2\n~B4:D18\tf=$$\n|A\t118\n|B\t78\n|C\t78\n|D\t78\n#\n@A8:A15,C8:C15\t5\t372\t36\t300\t250\tWhere the money goes\n%C9:C15\t8FD6C6\n" },
    { "Invoice",
        "A1\tInvoice\nA3\tYour company\nA4\tStreet and number\nA5\tCity\nD3\tNumber\nE3\t'0001\nD4\tDate\nE4\t=TODAY()\nD5\tTo pay until\nE5\t=E4+14\nA7\tCustomer\nA8\tStreet and number\nA9\tCity\nA11\tDescription\nB11\tQuantity\nC11\tUnit\nD11\tPrice\nE11\tAmount\nA12\tFirst item\nB12\t2\nC12\thours\nD12\t50\nA13\tSecond item\nB13\t1\nC13\tpiece\nD13\t80\nA14\tThird item\nB14\t5\nC14\tpieces\nD14\t12.5\nD20\tSum\nD21\tTax\nD22\tTotal\nC21\t19%\n"
        "E12\t=IF(B12=\"\",\"\",B12*D12)\nE13\t=IF(B13=\"\",\"\",B13*D13)\nE14\t=IF(B14=\"\",\"\",B14*D14)\nE15\t=IF(B15=\"\",\"\",B15*D15)\nE16\t=IF(B16=\"\",\"\",B16*D16)\nE17\t=IF(B17=\"\",\"\",B17*D17)\nE18\t=IF(B18=\"\",\"\",B18*D18)\nE20\t=SUM(E12:E18)\nE21\t=E20*C21\nE22\t=E20+E21\nA24\tPlease pay within 14 days. Thank you for your order.\n~A1\tb z=24 c=6D28D9\n~A3\tb\n~A7\tb\n~D3:D5\tc=6B7280\n~A11:E11\tb c=FFFFFF g=6D28D9\n~B11:E11\ta=r\n~A12:E18\tl=D9DCE3\n~D12:E22\tf=$$\n~D22:E22\tb z=13 t=2\n~A24\tc=6B7280\n~E3:E5\ta=r\n|A\t190\n|B\t60\n|C\t60\n|D\t84\n|E\t96\n#\n" },
    { "Expenses",
        "A1\tDate\nB1\tWhat\nC1\tGroup\nD1\tAmount\nA2\t=DATE(YEAR(TODAY()),1,4)\nB2\tSupermarket\nC2\tFood\nD2\t64.2\nA3\t=A2+2\nB3\tTrain ticket\nC3\tTravel\nD3\t38\nA4\t=A3+3\nB4\tCinema\nC4\tFree time\nD4\t24\nA5\t=A4+1\nB5\tMarket\nC5\tFood\nD5\t18.75\nA6\t=A5+4\nB6\tPhone bill\nC6\tHome\nD6\t29.99\nA7\t=A6+2\nB7\tRestaurant\nC7\tFood\nD7\t52.4\nA8\t=A7+5\nB8\tFuel\nC8\tTravel\nD8\t61.3\nA9\t=A8+3\nB9\tLamp\nC9\tHome\nD9\t45\n"
        "F1\tGroup\nG1\tTotal\nF2\tFood\nF3\tTravel\nF4\tFree time\nF5\tHome\nF6\tAll\nG2\t=SUMIF($C$2:$C$500,F2,$D$2:$D$500)\nG3\t=SUMIF($C$2:$C$500,F3,$D$2:$D$500)\nG4\t=SUMIF($C$2:$C$500,F4,$D$2:$D$500)\nG5\t=SUMIF($C$2:$C$500,F5,$D$2:$D$500)\nG6\t=SUM(G2:G5)\n~A1:D1\tb c=FFFFFF g=C2410C\n~F1:G1\tb c=FFFFFF g=C2410C\n~D1\ta=r\n~G1\ta=r\n~F6:G6\tb t=1\n~D2:D500\tf=$$\n~G2:G6\tf=$$\n~A2:A500\tf=dd/mm/yyyy a=l\n|A\t74\n|B\t120\n|C\t74\n|D\t76\n|E\t24\n|F\t80\n|G\t80\n^1\t0\n!A1:D9\n@F1:G5\t1\t352\t120\t290\t180\tTotal by group\n" },
    { "Week plan",
        "A1\tWeek plan\nA2\tTime\nB2\tMonday\nC2\tTuesday\nD2\tWednesday\nE2\tThursday\nF2\tFriday\nG2\tSaturday\nH2\tSunday\nA3\t8:00\nA4\t9:00\nA5\t10:00\nA6\t11:00\nA7\t12:00\nA8\t13:00\nA9\t14:00\nA10\t15:00\nA11\t16:00\nA12\t17:00\nA13\t18:00\nA14\t19:00\nA15\t20:00\nB4\tExample: meeting\nC7\tLunch\n~A1\tb z=20 c=1D4ED8\n~A2:H2\tb c=FFFFFF g=1D4ED8 a=c\n~A3:A15\tc=6B7280 a=c\n~A2:H15\tl=CBD5E1\n~B3:H15\tw v=t\n~G3:H15\tg=F1F5FB\n~B4\tg=DBEAFE\n~C7\tg=DCFCE7\n|A\t52\n|B\t86\n|C\t86\n|D\t86\n|E\t86\n|F\t86\n|G\t86\n|H\t86\n^2\t1\n#\n" },
    { "Marks",
        "A1\tName\nB1\tTest 1\nC1\tTest 2\nD1\tTest 3\nE1\tAverage\nF1\tPlace\nA2\tAnna\nB2\t82\nC2\t91\nD2\t77\nA3\tBen\nB3\t64\nC3\t70\nD3\t81\nA4\tCara\nB4\t95\nC4\t88\nD4\t93\nA5\tDavid\nB5\t58\nC5\t62\nD5\t49\nA6\tElif\nB6\t79\nC6\t85\nD6\t90\nA7\tFelix\nB7\t71\nC7\t66\nD7\t74\nA9\tAverage\nA10\tBest\n"
        "E2\t=AVERAGE(B2:D2)\nE3\t=AVERAGE(B3:D3)\nE4\t=AVERAGE(B4:D4)\nE5\t=AVERAGE(B5:D5)\nE6\t=AVERAGE(B6:D6)\nE7\t=AVERAGE(B7:D7)\nF2\t=RANK(E2,$E$2:$E$7)\nF3\t=RANK(E3,$E$2:$E$7)\nF4\t=RANK(E4,$E$2:$E$7)\nF5\t=RANK(E5,$E$2:$E$7)\nF6\t=RANK(E6,$E$2:$E$7)\nF7\t=RANK(E7,$E$2:$E$7)\nB9\t=AVERAGE(B2:B7)\nC9\t=AVERAGE(C2:C7)\nD9\t=AVERAGE(D2:D7)\nE9\t=AVERAGE(E2:E7)\nB10\t=MAX(B2:B7)\nC10\t=MAX(C2:C7)\nD10\t=MAX(D2:D7)\nE10\t=MAX(E2:E7)\n~A1:F1\tb c=FFFFFF g=0E7490\n~B1:F1\ta=r\n~A9:F10\tb g=E0F2F7\n~E2:E10\tf=0.0\n~B9:D9\tf=0.0\n%E2:E7\t7CC6D8\n|A\t92\n|B\t54\n|C\t54\n|D\t54\n|E\t80\n|F\t48\n^1\t1\n@A1:D7\t0\t400\t10\t340\t210\tResults\n" },
    { "Loan",
        "A1\tLoan\nA3\tAmount\nB3\t20000\nA4\tInterest per year\nB4\t4.5%\nA5\tYears\nB5\t5\nA7\tPayment per month\nB7\t=-PMT(B4/12,B5*12,B3)\nA8\tPaid in total\nB8\t=B7*B5*12\nA9\tInterest in total\nB9\t=B8-B3\nD3\tYear\nE3\tInterest\nF3\tPaid back\nG3\tStill open\n@LOAN\n~A1\tb z=20 c=9A3412\n~B3:B5\tg=FFF4D6 l=E9C46A\n~B3\tf=$$\n~B7:B9\tf=$$\n~A7:B7\tb z=13\n~D3:G3\tb c=FFFFFF g=9A3412 a=r\n~E4:G33\tf=$$\n|A\t120\n|B\t92\n|C\t24\n|D\t42\n|E\t84\n|F\t84\n|G\t92\n#\n@D3:F8\t0\t20\t170\t218\t170\tInterest and paying back\n" },
    { "To-do list",
        "A1\tDone\nB1\tTask\nC1\tWho\nD1\tUntil\nE1\tPriority\nB2\tFirst task\nC2\tMe\nD2\t=TODAY()+2\nE2\tHigh\nB3\tSecond task\nC3\tMe\nD3\t=TODAY()+7\nE3\tNormal\nB4\tThird task\nD4\t=TODAY()+14\nE4\tLow\nA2\tyes\nG1\tStill open\nH1\t=COUNTA(B2:B200)-COUNTIF(A2:A200,\"yes\")\n~A1:E1\tb c=FFFFFF g=4338CA\n~G1:H1\tb g=E0E7FF\n~A2:A200\ta=c\n~D2:D200\tf=dd/mm/yyyy a=l\n|A\t44\n|B\t210\n|C\t70\n|D\t76\n|E\t64\n|F\t24\n|G\t64\n|H\t36\n^1\t0\n!A1:E4\n?E2:E200\tHigh\tFFD9D6\tA3231C\n?A2:A200\tyes\tD3F5DF\t0B6B3A\n" },
};

static void build(struct book *o, int k) {
    if (k <= 0 || k >= LEN(TMPL)) {
        bk_ready(o);
        return;
    }
    struct ws *w = o->s[0];
    snprintf(w->name, sizeof(w->name), "%s", TMPL[k].name);
    char *s = strdup(TMPL[k].text), *save = NULL;
    for (char *l = strtok_r(s, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char *f[8];
        int n = 0;
        for (char *p = l; n < 8;) {
            f[n++] = p;
            p = strchr(p, '\t');
            if (!p) break;
            *p++ = 0;
        }
        struct area g;
        char kind = *l;
        const char *at = isalpha((u8)kind) ? l : l + 1;
        if (!strcmp(l, "@LOAN")) {
            for (int i = 1; i <= 30; i++) {
                int r = i + 2;
                bool one = i == 1;
                cell_type(o, 0, r, 3, sfmt("=IF(%d>$B$5,\"\",%d)", i, i));
                cell_type(o, 0, r, 4,
                    sfmt("=IF(D%d=\"\",\"\",-CUMIPMT($B$4/12,$B$5*12,$B$3,%d,%d,0))", r + 1, i * 12 - 11, i * 12));
                cell_type(o, 0, r, 5, sfmt("=IF(D%d=\"\",\"\",$B$7*12-E%d)", r + 1, r + 1));
                cell_type(o, 0, r, 6, sfmt("=IF(D%d=\"\",\"\",%s-F%d)", r + 1, one ? "$B$3" : sfmt("G%d", r), r + 1));
            }
            continue;
        }
        if (kind == '#') {
            w->nolines = true;
            continue;
        }
        if (kind == '^') {
            w->fr = atoi(l + 1);
            w->fc = n > 1 ? atoi(f[1]) : 0;
            continue;
        }
        if (kind == '|') {
            int c = l[1] - 'A';
            if (c >= w->ncol) {
                w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
                memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
                w->ncol = c + 1;
            }
            w->col[c].w = atof(f[1]);
            continue;
        }
        char *comma = kind == '@' ? strchr(l, ',') : NULL;
        if (comma) *comma = 0;
        if (!area_parse(at, &g)) continue;
        if (isalpha((u8)kind) && n > 1) {
            cell_type(o, 0, g.r0, g.c0, f[1]);
            continue;
        }
        if (kind == '!') {
            w->filtering = true;
            w->filter = g;
            continue;
        }
        if (kind == '%' || kind == '?') {
            w->cf = realloc(w->cf, (w->ncf + 1) * sizeof(*w->cf));
            struct cond q = {
                .g = g, .kind = kind == '%' ? CF_BARS : CF_EQUAL, .bg = RGB(strtoul(f[kind == '%' ? 1 : 2], NULL, 16))
            };
            if (kind == '?') {
                snprintf(q.text, sizeof(q.text), "%s", f[1]);
                q.col = RGB(strtoul(f[3], NULL, 16));
            }
            w->cf[w->ncf++] = q;
            continue;
        }
        if (kind == '@' && n >= 7) {
            struct area h;
            if (comma && area_parse(comma + 1, &h)) g = h;
            struct chart *c = chart_new(o, 0, g);
            if (comma) {
                area_parse(l + 1, &h);
                if (h.c0 == g.c0 - 2 || h.c0 == g.c0 - 1) { c->data = (struct area){ h.r0, h.c0, h.r1, h.c0 + 1 }; }
            }
            c->kind = atoi(f[1]);
            c->x = atof(f[2]);
            c->y = atof(f[3]);
            c->w = atof(f[4]);
            c->h = atof(f[5]);
            snprintf(c->title, sizeof(c->title), "%s", f[6]);
            if (comma) {
                c->head_row = c->head_col = true;
                c->by_row = false;
                c->labels = true;
            }
            w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
            w->ch[w->nch++] = c;
            continue;
        }
        if (kind == '~' && n > 1) {
            char *sv = NULL;
            char *look = f[1], *fm = strstr(look, "f=");
            if (fm && (fm == look || fm[-1] == ' ')) {
                char *e = strstr(fm, " a=");
                if (e) *e = 0;
                struct xf x = o->xf[0];
                x.fmt = fmt_id(o,
                    !strcmp(fm + 2, "$$")                              ? money_fmt()
                        : month_first && !strcmp(fm + 2, "dd/mm/yyyy") ? "mm/dd/yyyy"
                                                                       : fm + 2);
                area_look(o, 0, g, XF_FMT, x, 0);
                *fm = 0;
                if (e) {
                    struct xf y = o->xf[0];
                    y.align = e[3] == 'l' ? CA_LEFT : e[3] == 'c' ? CA_CENTER : CA_RIGHT;
                    area_look(o, 0, g, XF_ALIGN, y, 0);
                }
            }
            for (char *q = strtok_r(look, " ", &sv); q; q = strtok_r(NULL, " ", &sv)) {
                struct xf x = o->xf[0];
                const char *v = q[1] == '=' ? q + 2 : "";
                color c = RGB(strtoul(v, NULL, 16));
                switch (*q) {
                case 'b':
                    x.fl = C_BOLD;
                    area_look(o, 0, g, XF_FL, x, C_BOLD);
                    break;
                case 'z':
                    x.size = atoi(v) * 2;
                    area_look(o, 0, g, XF_SIZE, x, 0);
                    break;
                case 'c':
                    x.col = c;
                    area_look(o, 0, g, XF_COL, x, 0);
                    break;
                case 'g':
                    x.bg = c;
                    area_look(o, 0, g, XF_BG, x, 0);
                    break;
                case 'a':
                    x.align = *v == 'r' ? CA_RIGHT : *v == 'c' ? CA_CENTER : CA_LEFT;
                    area_look(o, 0, g, XF_ALIGN, x, 0);
                    break;
                case 'w':
                    x.wrap = 1;
                    area_look(o, 0, g, XF_WRAP, x, 0);
                    break;
                case 'v':
                    x.valign = CV_TOP;
                    area_look(o, 0, g, XF_VALIGN, x, 0);
                    break;
                case 'l':
                case 't':
                    x.bc = *q == 'l' ? c : 0;
                    memset(x.b, *q == 'l' ? 1 : atoi(v), 4);
                    area_look(o, 0, g, XF_BORDER, x, *q == 'l' ? BO_ALL : BO_TOP);
                    break;
                }
            }
        }
    }
    free(s);
    bk_ready(o);
}

// ---- files --------------------------------------------------------------------------------------
static void show(struct book *n) {
    E.on = false;
    FI.open = SO.open = DL.open = names_open = false;
    ask_what = 0;
    forget_copy();
    bk_free(b);
    b = n;
    picked_chart = -1;
    side = SIDE_NONE;
    finding = false;
    matches = 0;
    grp = NULL;
    want_x = want_y = 0;
    pos_dirty();
}

static void fresh(int k) {
    struct book *n = bk_new();
    build(n, k);
    show(n);
}

static int load(const char *p, char *err, int n) {
    struct book *o = bk_new();
    if (book_load(o, p, err, n)) {
        bk_free(o);
        return -1;
    }
    show(o);
    return 0;
}

static int store(const char *p, char *err, int n) { return book_save(b, p, err, n); }

static int to_pdf(const char *p) {
    int r = book_pdf(b, p);
    pos_dirty();
    return r;
}

static void saved(bool yes) {
    b->saved = yes ? b->id : ~0u;
    if (yes) b->lost = 0;
}

static bool dirty(void) { return bk_dirty(b); }
static u32 rev(void) { return b->id; }

static const char *loss(void) {
    static char t[300];
    static const struct {
        int f;
        const char *n;
    } L[] = { { SL_NOTES, "notes" }, { SL_PICTURES, "pictures" }, { SL_RULES, "some colour rules" },
        { SL_PIVOT, "pivot tables" }, { SL_MACROS, "macros" }, { SL_CHARTS, "some charts" },
        { SL_LISTS, "drop-down lists" }, { SL_LINKS, "links" }, { SL_FORMULAS, "formulas that are not known here" } };
    *t = 0;
    int n = 0;
    for (int i = 0; i < LEN(L); i++)
        if (b->lost & L[i].f) n += snprintf(t + n, sizeof(t) - n, "%s%s", n ? ", " : "", L[i].n);
    return t;
}

static const char *poor(const char *path) {  // what a csv file has no place for
    if (!ext_in(path, "csv tsv tab txt")) return "";
    int fo = 0, lk = 0, ch = 0;
    for (int i = 0; i < b->ns; i++) {
        ch += b->s[i]->nch;
        for (int r = 0; r < b->s[i]->nrow; r++) {
            const struct wrow *q = b->s[i]->row[r];
            for (int j = 0; q && j < q->n; j++) {
                fo += q->c[j].t == V_FORM;
                const struct xf *x = &b->xf[q->c[j].xf];
                lk += x->bg || x->fl || x->col || x->size != 22;
            }
        }
    }
    return b->ns > 1 ? "several tables, formulas and colours"
        : ch         ? "charts"
        : fo         ? "formulas"
        : lk         ? "colours and fonts"
                     : "";
}

static void suggest(char *t, int n) {
    char s[400];
    for (int r = 0; r < MIN(b->s[0]->nrow, 5); r++)
        for (int c = 0; c < 5; c++) {
            struct val v;
            cell_text(b, 0, r, c, s, sizeof(s), NULL, &v);
            if (v.t != V_TEXT) continue;
            snprintf(t, n, "%s", s);
            for (char *p = t; *p; p++)
                if (*p == '\n') *p = ' ';
            int l = strlen(t);
            while (l && l == n - 1 && (u8)t[l - 1] >= 0x80) t[--l] = 0;
            return;
        }
}

static const char *tmpl(int i) { return TMPL[i].name; }

static void preview(struct ui *u, struct rect k, int i) {
    static struct book *p[LEN(TMPL)];
    if (!p[i]) {
        p[i] = bk_new();
        build(p[i], i);
    }
    pos_ready(p[i], 0);
    const struct ws *w = p[i]->s[0];
    float all = col_x(w->maxc);
    for (int j = 0; j < w->nch; j++) all = MAX(all, w->ch[j]->x + w->ch[j]->w);
    float z = k.w / clampf(all + 8, 420, 760);
    struct area g = { 0, 0, row_at(k.h / z), col_at(k.w / z) };
    cells_draw(u->c, p[i], 0, g, k.x, k.y, z, 0, -1, -1);
    for (int j = 0; j < w->nch; j++) {
        struct chart *c = w->ch[j];
        struct rect q = R(k.x + c->x * z, k.y + c->y * z, c->w * z, c->h * z);
        fill(u->c, q, RGB(0xFFFFFF));
        chart_draw(u->c, p[i], c, q, z, false);
    }
    pos_dirty();
}

static void picked(int what, const char *p) {
    (void)what;
    say(sfmt("“%s” is no table that Sheets can read", base_name(p)), true);
}

static struct office of = { .app = "sheets",
    .title = "Sheets",
    .what = "spreadsheet",
    .ext = "xlsx",
    .reads = "xlsx xlsm xltx ods ots xls xlt csv tsv tab",
    .writes = "xlsx ods csv tsv",
    .kinds = "xlsx Excel workbook|ods OpenDocument table|pdf PDF document|csv Values with commas|tsv Values with tabs",
    .ntmpl = LEN(TMPL),
    .tmpl = tmpl,
    .ratio = 0.68f,
    .preview = preview,
    .fresh = fresh,
    .load = load,
    .store = store,
    .pdf = to_pdf,
    .saved = saved,
    .dirty = dirty,
    .rev = rev,
    .loss = loss,
    .poor = poor,
    .suggest = suggest,
    .picked = picked };

// ---- the toolbar --------------------------------------------------------------------------------
enum {
    NF_GENERAL,
    NF_NUMBER,
    NF_MONEY,
    NF_PERCENT,
    NF_DATE,
    NF_LONG,
    NF_TIME,
    NF_BOTH,
    NF_SPAN,
    NF_SCI,
    NF_FRAC,
    NF_TEXT,
    NF_SEP,
    NF_MORE
};

static int fmt_kind(const char *f) {
    if (!strcasecmp(f, "General")) return NF_GENERAL;
    if (!strcmp(f, "@")) return NF_TEXT;
    if (fmt_date(f)) {
        if (strchr(f, '[')) return NF_SPAN;
        bool d = strpbrk(f, "dDyY"), t = strpbrk(f, "hHsS");
        return d && t ? NF_BOTH : t ? NF_TIME : strcasestr(f, "mmmm") ? NF_LONG : NF_DATE;
    }
    if (strchr(f, '%')) return NF_PERCENT;
    if (strstr(f, "[$") || strchr(f, '"') || strchr(f, '$')) return NF_MONEY;
    if (strstr(f, "E+")) return NF_SCI;
    if (strchr(f, '?')) return NF_FRAC;
    return NF_NUMBER;
}

static const char *fmt_of(int k) {
    switch (k) {
    case NF_NUMBER: return "#,##0.00";
    case NF_MONEY: return money_fmt();
    case NF_PERCENT: return "0.0%";
    case NF_DATE: return month_first ? "mm/dd/yyyy" : "dd/mm/yyyy";
    case NF_LONG: return "d mmmm yyyy";
    case NF_TIME: return "h:mm";
    case NF_BOTH: return month_first ? "mm/dd/yyyy h:mm" : "dd/mm/yyyy h:mm";
    case NF_SPAN: return "[h]:mm";
    case NF_SCI: return "0.00E+00";
    case NF_FRAC: return "# ?\?/??";
    case NF_TEXT: return "@";
    default: return "General";
    }
}

static bool commit(void) { return ed_done(false); }
static void insert_func(const char *name) {
    if (!commit()) return;
    ed_start(sfmt("=%s(", name), false);
    O->take_focus = true;
}

static struct wpage *page_change(void) {
    begin(NULL);
    return &own_ws(b, b->cur)->pg;
}

static void ribbon(struct ui *u, struct rect *r) {
    enum { HOME, INSERT, PAGE, FORMULAS, DATA, VIEW };
    static int tab;
    struct ribbon rb;
    if (!rb_begin(&rb, u, r, "Home|Insert|Page|Formulas|Data|View", &tab)) return;
    struct xf q = now_xf(), x = q;
    color c;
    int m;
    switch (tab) {
    case HOME: {
        if (rb_big(&rb, "paste", "Paste", "Paste (Ctrl+V)", 0)) do_it(u, X_PASTE);
        m = rb_lines(&rb, 108, "cut:Cut|copy:Copy|brush:Copy the look");
        static bool painting;
        if (m == 0) do_it(u, X_CUT);
        else if (m == 1) do_it(u, X_COPY);
        else if (m == 2) {
            do_it(u, X_COPY);
            painting = true;
            say("Now choose the cells that shall look the same, and press “Paste the look”.", false);
        }
        m = rb_lines(&rb, 124,
            painting && K.w ? "paste:Paste the look|hash:Paste the values|swap:Paste turned"
                : K.w       ? "paste:Paste the look|hash:Paste the values|swap:Paste turned"
                            : "paste:!Paste the look|hash:!Paste the values|swap:!Paste turned");
        if (m >= 0) do_it(u, (int[]){ X_LOOK, X_VALUES, X_TURN }[m]);
        rb_name(&rb, "Clipboard");
        struct rect g = rb_space(&rb, 252), r1 = cut_top(&g, 29), r2 = g;
        const char *f = fnt_menu(u, center(cut_left(&r1, 128), 124, 27), b->font, b->nfont, q.font);
        if (f && commit()) {
            x.font = bk_font(b, f);
            look(XF_FONT, x, 0);
        }
        static char sz[200];
        static const int Z[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72 };
        int half[16], k = 0, at = -1, n = 0;
        for (int i = 0; i < LEN(Z); i++) {
            if (at < 0 && q.size <= Z[i] * 2) {
                if (q.size < Z[i] * 2) {
                    n += snprintf(sz + n, sizeof(sz) - n, "%s%g", k ? "|" : "", q.size / 2.0);
                    half[k++] = q.size;
                    at = k - 1;
                } else at = k;
            }
            n += snprintf(sz + n, sizeof(sz) - n, "%s%d", k ? "|" : "", Z[i]);
            half[k++] = Z[i] * 2;
        }
        static int s;
        s = MAX(at, 0);
        struct rect zr = center(cut_left(&r1, 62), 58, 27);
        if (dropdown(u, zr, sz, &s) && commit()) {
            x.size = half[s];
            look(XF_SIZE, x, 0);
        }
        tooltip(u, zr, "Size");
        for (int up = 1; up >= 0; up--) {
            struct rect a = center(cut_left(&r1, 30), 28, 27);
            bool did = button(u, a, " ", B_GHOST);
            text(u->c, F_MED, up ? T.fs + 3 : T.fs - 0.5f, a.x + 6, a.y + (up ? 4 : 7), "A", T.text);
            icon(u->c, up ? "chevron-up" : "chevron-down", R(a.x + 17, a.y + 4, 9, 9), T.accent);
            tooltip(u, a, up ? "Larger letters" : "Smaller letters");
            if (did && commit()) {
                x = q;
                x.size = CLAMP(q.size + (up ? 2 : -2), 8, 400);
                look(XF_SIZE, x, 0);
            }
        }
        if (tool(u, &r2, "bold", "Bold (Ctrl+B)", q.fl & C_BOLD)) do_it(u, X_BOLD);
        if (tool(u, &r2, "italic", "Italic (Ctrl+I)", q.fl & C_ITALIC)) do_it(u, X_ITALIC);
        if (tool(u, &r2, "underline", "Underline (Ctrl+U)", q.fl & C_UNDER)) do_it(u, X_UNDER);
        if (tool(u, &r2, "strike", "Strikethrough", q.fl & C_STRIKE)) do_it(u, X_STRIKE);
        static int kind = 1;
        static char bo[300];
        if (tool(u, &r2, "borders", "Lines", false)) menu_open(u, "lines");
        snprintf(bo, sizeof(bo),
            "All lines|Around|Only inside|-|Above|Below|Left|Right|Double below|-|eraser:No lines|-|%sThin|%sThick|%sDashed",
            kind == 1 ? "*" : "", kind == 2 ? "*" : "", kind == 3 ? "*" : "");
        m = menu(u, "lines", bo);
        static const int BO[] = { BO_ALL, BO_OUTER, BO_INNER, -1, BO_TOP, BO_BOTTOM, BO_LEFT, BO_RIGHT, BO_BOTTOM2, -1,
            BO_NONE };
        if (m >= 12) {
            kind = m - 11;
            menu_open(u, "lines");
        } else if (m >= 0 && BO[m] >= 0 && commit()) {
            x = q;
            x.bc = 0;
            memset(x.b, kind, 4);
            look(XF_BORDER, x, BO[m]);
        }
        if (color_tool(u, &r2, "bucket", "Colour of the cell", "paper", q.bg, "None", &c) && commit()) {
            x = q;
            x.bg = c;
            look(XF_BG, x, 0);
        }
        if (color_tool(u, &r2, "text-cursor", "Text colour", "ink", q.col, "Automatic", &c) && commit()) {
            x = q;
            x.col = c;
            look(XF_COL, x, 0);
        }
        rb_name(&rb, "Font");
        g = rb_space(&rb, 126), r1 = cut_top(&g, 29), r2 = g;
        static const char *const HI[] = { "", "align-left", "align-center", "align-right" },
                                 *const HT[] = { "", "Left (Ctrl+L)", "Centre (Ctrl+E)", "Right (Ctrl+R)" },
                                 *const VI[] = { "align-top", "align-middle", "align-bottom" },
                                 *const VT[] = { "At the top of the cell", "Half way up", "At the bottom" };
        for (int i = 0; i < 3; i++)
            if (tool(u, &r1, VI[i], VT[i], q.valign == 2 - i) && commit()) {
                x = q;
                x.valign = 2 - i;
                look(XF_VALIGN, x, 0);
            }
        if (tool(u, &r1, "wrap", "Break long texts", q.wrap)) do_it(u, X_WRAP);
        for (int i = 1; i < 4; i++)
            if (tool(u, &r2, HI[i], HT[i], q.align == i) && commit()) {
                x = q;
                x.align = q.align == i ? 0 : i;
                look(XF_ALIGN, x, 0);
            }
        if (tool(u, &r2, "merge", "Join or split cells", join_at(W, W->cr, W->cc) != NULL)) do_it(u, X_JOIN);
        rb_name(&rb, "Alignment");
        g = rb_space(&rb, 158), r1 = cut_top(&g, 29), r2 = g;
        static char fm[400];
        char a[40];
        struct val v = { .t = V_NUM };
        v.n = 1234.5;
        fmt_val(a, sizeof(a), &v, money_fmt(), NULL);
        snprintf(fm, sizeof(fm),
            "General|Number\t1,234.50|Currency\t%s|Percent\t12.5%%|Date\t%s|Long date\t24 December 2026|Time\t14:30|Date and time|Duration\t26:30|Scientific\t1.23E+03|Fraction\t1 1/2|Text|-|More formats…",
            a, month_first ? "12/24/2026" : "24/12/2026");
        static int nf;
        nf = fmt_kind(b->fmt[q.fmt]);
        struct rect nr = center(r1, 154, 27);
        if (dropdown(u, nr, fm, &nf) && commit()) {
            if (nf == NF_MORE) do_it(u, X_FORMAT);
            else if (nf != NF_SEP) set_fmt(fmt_of(nf));
        }
        tooltip(u, nr, "What the value is shown as");
        struct rect mo = center(cut_left(&r2, 31), 29, 29);
        if (button(u, mo, money, B_GHOST | B_SMALL) && commit()) set_fmt(money_fmt());
        tooltip(u, mo, "Money");
        if (tool(u, &r2, "percent", "Per cent", false) && commit()) set_fmt("0%");
        struct rect th = center(cut_left(&r2, 31), 29, 29);
        bool sep = button(u, th, " ", B_GHOST);
        text_in(u->c, th, A_CENTER, F_MED, T.fs - 2, "1,00", T.text);
        if (sep && commit()) set_fmt("#,##0.00");
        tooltip(u, th, "With separators for the thousands");
        if (tool(u, &r2, "decimal-less", "Fewer decimals", false) && commit()) decimals(-1);
        if (tool(u, &r2, "decimal-more", "More decimals", false) && commit()) decimals(1);
        rb_name(&rb, "Number");
        if (rb_big(&rb, "palette", "Colours\nby value", "Bars, scales and rules that colour the cells",
                side == SIDE_RULES ? B_ON : 0))
            do_it(u, X_RULES);
        rb_name(&rb, "Look");
        m = rb_lines(&rb, 144, "plus:Insert rows|trash:Delete rows|ruler:Height of the row…");
        if (m >= 0) do_it(u, (int[]){ X_ROWS_IN, X_ROWS_OUT, X_HEIGHT }[m]);
        m = rb_lines(&rb, 164, "plus:Insert columns|trash:Delete columns|ruler:Width of the column…");
        if (m >= 0) do_it(u, (int[]){ X_COLS_IN, X_COLS_OUT, X_WIDTH }[m]);
        rb_name(&rb, "Cells");
        if (rb_big(&rb, "sigma", "Sum", "Adds up the numbers (Alt+=)", 0)) do_it(u, X_SUM);
        m = rb_lines(&rb, 112,
            finding            ? "sort:Sort upwards|filter:Filter|search:*Find"
                : W->filtering ? "sort:Sort upwards|filter:*Filter|search:Find"
                               : "sort:Sort upwards|filter:Filter|search:Find");
        if (m == 0) do_it(u, X_SORT_UP);
        else if (m == 1) do_it(u, X_FILTER);
        else if (m == 2 && finding) finding = false, O->take_focus = true;
        else if (m == 2) do_it(u, X_FIND);
        rb_name(&rb, "Edit");
        break;
    }
    case INSERT:
        if (rb_big(&rb, "chart", "Chart", "From the selected cells", side == SIDE_CHART ? B_ON : 0)) do_it(u, X_CHART);
        rb_name(&rb, "Charts");
        if (rb_big(&rb, "sigma", "Function", "All functions with their explanation", 0)) do_it(u, X_FUNC);
        if (rb_big(&rb, "tag", "Name", "A name for the selected cells, to use in formulas", 0)) do_it(u, X_NAMES);
        rb_name(&rb, "Formulas");
        if (rb_big(&rb, "calendar", "Date", "Today", 0)) do_it(u, X_DATE);
        if (rb_big(&rb, "clock", "Time", "Now", 0)) do_it(u, X_TIME);
        rb_name(&rb, "Now");
        if (rb_big(&rb, "align-justify", "Rows", "As many rows as are selected", 0)) do_it(u, X_ROWS_IN);
        if (rb_big(&rb, "columns", "Columns", "As many columns as are selected", 0)) do_it(u, X_COLS_IN);
        if (rb_big(&rb, "file-plus", "Table", "One more table in this file", 0)) do_it(u, X_TAB_NEW);
        rb_name(&rb, "Room");
        break;
    case PAGE: {
        const struct wpage *g = &W->pg;
        static char it[300];
        if (rb_big(&rb, "file", "Paper", "Size of the paper", 0)) menu_open(u, "paper");
        int n = 0;
        for (int i = 0; i < 5; i++)
            n += snprintf(it + n, sizeof(it) - n, "%s%s%s", i ? "|" : "", g->paper == i ? "*" : "", PAPERS[i].name);
        m = menu(u, "paper", it);
        if (m >= 0) page_change()->paper = m;
        if (rb_big(&rb, g->turn == 2 ? "display" : "phone", "Direction", "Upright or sideways", 0))
            menu_open(u, "turn");
        m = menu(u, "turn",
            g->turn == 1       ? "What suits|*Upright|Sideways"
                : g->turn == 2 ? "What suits|Upright|*Sideways"
                               : "*What suits|Upright|Sideways");
        if (m >= 0) page_change()->turn = m;
        if (rb_big(&rb, "maximize", "Margins", "The empty space around the table", 0)) menu_open(u, "margins");
        m = menu(u, "margins", "Normal: 1.3 cm|Narrow: 0.6 cm|Wide: 2.5 cm");
        if (m >= 0) {
            struct wpage *k = page_change();
            k->ml = k->mr = k->mt = k->mb = m == 0 ? 0 : m == 1 ? 18 : 70.9f;
        }
        rb_name(&rb, "Page");
        m = rb_lines(&rb, 188,
            g->fit == 1       ? "*As wide as the page|All of it on one page|Real size"
                : g->fit == 2 ? "As wide as the page|*All of it on one page|Real size"
                              : "As wide as the page|All of it on one page|*Real size");
        if (m >= 0) page_change()->fit = m == 2 ? 0 : m + 1;
        rb_name(&rb, "Size on paper");
        m = rb_lines(&rb, 188,
            g->lines     ? g->mid ? "grid:*Lines between the cells|align-center:*In the middle of the page"
                                  : "grid:*Lines between the cells|align-center:In the middle of the page"
                : g->mid ? "grid:Lines between the cells|align-center:*In the middle of the page"
                         : "grid:Lines between the cells|align-center:In the middle of the page");
        if (m == 0) {
            struct wpage *k = page_change();
            k->lines = !k->lines;
        } else if (m == 1) {
            struct wpage *k = page_change();
            k->mid = !k->mid;
        }
        rb_name(&rb, "On paper");
        if (rb_big(&rb, "download", "Make\na PDF", "Ctrl+P", 0)) do_it(u, X_PDF);
        rb_name(&rb, "Export");
        break;
    }
    case FORMULAS: {
        if (rb_big(&rb, "sigma", "Sum", "Alt+=", 0)) do_it(u, X_SUM);
        m = rb_lines(&rb, 92, "Average|Count|Largest");
        static const char *const FN[] = { "AVERAGE", "COUNT", "MAX" };
        if (m >= 0 && commit()) {
            autosum(FN[m]);
            O->take_focus = true;
        }
        rb_name(&rb, "Add up");
        static const struct {
            const char *name, *items, *fn[3];
            int w;
        } FG[] = {
            { "Conditions", "If|If there is an error|Count if", { "IF", "IFERROR", "COUNTIF" }, 138 },
            { "Look up", "Look up in a column|Look up in a row|Place of a value", { "VLOOKUP", "HLOOKUP", "MATCH" },
                142 },
            { "Text", "Join texts|Part of a text|Number of letters", { "CONCATENATE", "MID", "LEN" }, 134 },
            { "Date", "Today|Date|Days between", { "TODAY", "DATE", "DAYS" }, 112 },
            { "Money", "Payment of a loan|Value later|Value today", { "PMT", "FV", "PV" }, 136 },
        };
        for (int i = 0; i < LEN(FG); i++) {
            m = rb_lines(&rb, FG[i].w, FG[i].items);
            if (m >= 0) insert_func(FG[i].fn[m]);
            rb_name(&rb, FG[i].name);
        }
        if (rb_big(&rb, "book", "All\nfunctions", "With their explanation", 0)) do_it(u, X_FUNC);
        if (rb_big(&rb, "tag", "Names", "Names for cells", 0)) do_it(u, X_NAMES);
        if (rb_big(&rb, "refresh", "Calculate\nagain", "F9", 0)) do_it(u, X_COUNT_AGAIN);
        rb_name(&rb, "Formulas");
        break;
    }
    case DATA:
        if (rb_big(&rb, "arrow-up", "Sort\nupwards", "By the column of the cursor", 0)) do_it(u, X_SORT_UP);
        if (rb_big(&rb, "arrow-down", "Sort\ndownwards", "By the column of the cursor", 0)) do_it(u, X_SORT_DOWN);
        if (rb_big(&rb, "sort", "Several\ncolumns", "Sort by up to three columns", 0)) do_it(u, X_SORT);
        rb_name(&rb, "Sort");
        if (rb_big(&rb, "filter", "Filter", "Show only some rows (Ctrl+Shift+L)", W->filtering ? B_ON : 0))
            do_it(u, X_FILTER);
        rb_name(&rb, "Filter");
        if (rb_big(&rb, "copy", "No row\ntwice", "Takes away rows that are there more than once", 0) && commit()) {
            struct area g = work_area();
            drop_twins(g, looks_head(g));
        }
        if (rb_big(&rb, "columns", "Split\ntexts", "One cell becomes several: a;b;c", 0)) menu_open(u, "split");
        m = menu(u, "split", "At every comma|At every semicolon|At every space|At every tab|At every slash");
        if (m >= 0 && commit()) split_cells(",; \t/"[m]);
        if (rb_big(&rb, "palette", "Colours\nby value", "Bars, scales and rules", side == SIDE_RULES ? B_ON : 0))
            do_it(u, X_RULES);
        rb_name(&rb, "Tools");
        m = rb_lines(&rb, 128, "arrow-down:Fill downwards|arrow-right:Fill to the right|eraser:Clear the contents");
        if (m >= 0) do_it(u, (int[]){ X_DOWN, X_RIGHT, X_CLEAR }[m]);
        rb_name(&rb, "Fill");
        break;
    case VIEW:
        if (rb_big(&rb, "snow", W->fr || W->fc ? "Stop\nfreezing" : "Freeze",
                "Rows above and columns left of the cursor stay in view", W->fr || W->fc ? B_ON : 0))
            do_it(u, X_FREEZE);
        if (rb_big(&rb, "grid", "Lines", "Lines between the cells", W->nolines ? 0 : B_ON)) do_it(u, X_LINES);
        rb_name(&rb, "Table");
        m = rb_lines(&rb, 148, "eye-off:Hide rows|eye-off:Hide columns|maximize:As wide as the text");
        if (m >= 0) do_it(u, (int[]){ X_HIDE_R, X_HIDE_C, X_FIT_C }[m]);
        m = rb_lines(&rb, 148, "eye:Show hidden rows|eye:Show hidden columns|maximize:As high as the text");
        if (m >= 0) do_it(u, (int[]){ X_SHOW_R, X_SHOW_C, X_FIT_R }[m]);
        rb_name(&rb, "Rows and columns");
        if (rb_big(&rb, "zoom-in", "Larger", "Ctrl++", 0)) do_it(u, X_ZIN);
        if (rb_big(&rb, "zoom-out", "Smaller", "Ctrl+−", 0)) do_it(u, X_ZOUT);
        if (rb_big(&rb, "file", "100 %", "Ctrl+0", 0)) do_it(u, X_Z100);
        if (rb_big(&rb, "fullscreen", "Full\nscreen", "F11", u->state & 4 ? B_ON : 0)) do_it(u, X_FULL);
        rb_name(&rb, "Size");
        break;
    }
    rb_end(&rb);
}

static void goto_name(const char *t) {
    struct area g;
    char s[90];
    snprintf(s, sizeof(s), "%s", t);
    for (int i = 0; i < b->nnm; i++)
        if (!cmp_text(b->nm[i].name, s)) {
            snprintf(s, sizeof(s), "%.80s", b->nm[i].f->src);
            break;
        }
    char *x = strrchr(s, '!'), *p = s;
    int sh = b->cur;
    if (x) {
        *x = 0;
        if (*p == '\'') {
            p++;
            char *q = strrchr(p, '\'');
            if (q) *q = 0;
        }
        sh = ws_find(b, p, -1);
        p = x + 1;
    }
    char z[90];
    int n = 0;
    for (; *p; p++)
        if (*p != '$') z[n++] = *p;
    z[n] = 0;
    if (sh >= 0 && area_parse(z, &g)) {
        b->cur = sh;
        b->s[sh]->hidden = false;
        pick_area(g);
        W->ar = g.r1;
        W->ac = g.c1;
        reveal = true;
        return;
    }
    struct str o = { 0 };
    struct area v = sel();
    put_sheet(&o, W->name);
    char c0[8], c1[8];
    col_name(c0, v.c0);
    col_name(c1, v.c1);
    putf(&o, "$%s$%d", c0, v.r0 + 1);
    if (v.r0 != v.r1 || v.c0 != v.c1) putf(&o, ":$%s$%d", c1, v.r1 + 1);
    begin(NULL);
    if (bk_name(b, t, o.b)) say(sfmt("“%s” now means %s", t, o.b), false);
    else {
        bk_undo(b, false);
        say(sfmt("“%s” is neither a cell nor a possible name", t), true);
    }
    free(o.b);
}

static u64 grid_id(struct ui *u) { return ptr_id(u, &grid); }

static void formula_bar(struct ui *u, struct rect t) {
    fill(u->c, t, T.dark ? T.bg : RGB(0xFFFFFF));
    fill(u->c, R(t.x, t.y + t.h - 1, t.w, 1), T.line);
    struct rect n = cut_left(&t, 104);
    static bool naming;
    if (u->focus == grid_id(u) || E.on) naming = false;
    struct ws *w = W;
    if (!naming) {
        struct area g = sel(), j = join_or(w, w->cr, w->cc);
        const char *nm = NULL;
        for (int i = 0; i < b->nnm && !nm; i++) {
            int s = b->cur;
            struct tok k;
            const char *src = b->nm[i].f->src;
            int e = fm_tok(src, 0, &k);
            if (k.t == TK_REF && !src[e] && same_area(k.g, g)) {
                if (k.shn) {
                    struct str q = { 0 };
                    put_sheet(&q, w->name);
                    s = q.n == k.shn + 1 && !strncmp(q.b, src, k.shn) ? b->cur : -1;
                    free(q.b);
                }
                if (s == b->cur) nm = b->nm[i].name;
            }
        }
        snprintf(name_buf, sizeof(name_buf), "%s",
            picked_chart >= 0     ? "Chart"
                : nm              ? nm
                : same_area(g, j) ? area_name(one(g.r0, g.c0))
                                  : area_name(g));
    }
    int e = textbox(u, inset2(n, 6, 3), name_buf, sizeof(name_buf), "Cell", E_PLAIN | E_CENTER);
    if (e == 1) naming = true;
    if (e == 2) {
        if (*name_buf && naming) goto_name(name_buf);
        naming = false;
        O->take_focus = true;
        u->again = true;
    }
    tooltip(u, n, "Go to a cell, or type a new name for the selected cells");
    fill(u->c, R(n.x + n.w, n.y + 6, 1, n.h - 13), T.line);
    struct rect f = center(cut_left(&t, 36), 28, 25);
    if (E.on) {
        if (icon_button(u, center(cut_left(&t, 26), 25, 25), "close", "Forget it (Esc)", 0)) {
            ed_stop();
            u->again = true;
        }
        if (icon_button(u, center(cut_left(&t, 26), 25, 25), "check", "Take it (Enter)", 0)) {
            commit();
            u->again = true;
        }
    }
    if (button(u, f, " ", B_GHOST)) {
        if (!E.on) ed_start("=", false);
        DL.open = true;
        DL.fmt = false;
        *DL.q = 0;
        DL.sel = 0;
        u->focus = 0;
    }
    text_in(u->c, f, A_CENTER, F_SERIFITALIC, T.fs + 2, "fx", T.dim);
    tooltip(u, f, "Functions");
    struct rect k = inset2(t, 4, 2);
    u64 id = ptr_id(u, &E.bx);
    int h = ui_hit(u, id, k);
    if (h & H_HOVER) u->cursor = CUR_TEXT;
    if (h & H_PRESS && picked_chart < 0) {
        if (!E.on) ed_start(NULL, true);
        E.bar = true;
        O->take_focus = true;
        u->again = true;
    }
    if (E.on) {
        ed_mouse(u, k, F_REG, T.fs, true, E.bx, h);
        ed_draw(u, k, F_REG, T.fs, true, E.bar, &E.bx, T.text, T.dark);
    } else if (picked_chart < 0) {
        char *s = cell_source(b, b->cur, w->cr, w->cc);
        for (char *p = s; *p; p++)
            if (*p == '\n') *p = ' ';
        text_in(u->c, inset2(k, 3, 0), A_LEFT, F_REG, T.fs, s, T.text);
        free(s);
    }
}

// ---- the table ----------------------------------------------------------------------------------
static float Z, FX, FY;  // logical pixels per point; the frozen part

static struct rect spot(struct area g) {  // where cells are in the window
    const struct ws *w = W;
    double x0 = col_x(g.c0) * Z - (g.c0 >= w->fc ? w->sx * Z : 0),
           y0 = row_y(g.r0) * Z - (g.r0 >= w->fr ? w->sy * Z : 0),
           x1 = col_x(g.c1 + 1) * Z - (g.c1 >= w->fc ? w->sx * Z : 0),
           y1 = row_y(g.r1 + 1) * Z - (g.r1 >= w->fr ? w->sy * Z : 0);
#define LIM(v) ((float)clampf(v, -4000, 12000))
    x0 = LIM(x0);
    y0 = LIM(y0);
    x1 = LIM(x1);
    y1 = LIM(y1);
    return R(grid.x + x0, grid.y + y0, x1 - x0, y1 - y0);
}

static int row_under(float my) {
    float y = my - grid.y;
    return row_at(y < FY ? MAX(y, 0) / Z : y / Z + W->sy);
}

static int col_under(float mx) {
    float x = mx - grid.x;
    return col_at(x < FX ? MAX(x, 0) / Z : x / Z + W->sx);
}

static void outline_of(struct canvas *c, struct rect r, float wd, color col, bool dash, float phase) {
    if (!dash) {
        fill(c, R(r.x - wd / 2, r.y - wd / 2, r.w + wd, wd), col);
        fill(c, R(r.x - wd / 2, r.y + r.h - wd / 2, r.w + wd, wd), col);
        fill(c, R(r.x - wd / 2, r.y, wd, r.h), col);
        fill(c, R(r.x + r.w - wd / 2, r.y, wd, r.h), col);
        return;
    }
    struct box o = c->clip;
    float bx = o.x0 / c->s - c->ox - 12, by = o.y0 / c->s - c->oy - 12, ex = o.x1 / c->s - c->ox,
          ey = o.y1 / c->s - c->oy;
    for (float x = MAX(r.x, bx - fmodf(bx - r.x, 8)) - phase; x < MIN(r.x + r.w, ex); x += 8) {
        float a = MAX(x, r.x), e = MIN(x + 5, r.x + r.w);
        if (e > a) {
            fill(c, R(a, r.y - wd / 2, e - a, wd), col);
            fill(c, R(a, r.y + r.h - wd / 2, e - a, wd), col);
        }
    }
    for (float y = MAX(r.y, by - fmodf(by - r.y, 8)) - phase; y < MIN(r.y + r.h, ey); y += 8) {
        float a = MAX(y, r.y), e = MIN(y + 5, r.y + r.h);
        if (e > a) {
            fill(c, R(r.x - wd / 2, a, wd, e - a), col);
            fill(c, R(r.x + r.w - wd / 2, a, wd, e - a), col);
        }
    }
}

static struct rect chart_rect(const struct chart *k, double ox, double oy) {
    return R(ox + k->x * Z, oy + k->y * Z, k->w * Z, k->h * Z);
}

static struct rect grip(struct rect r, int i) {
    static const float P_[8][2] = { { 0, 0 }, { 0.5f, 0 }, { 1, 0 }, { 1, 0.5f }, { 1, 1 }, { 0.5f, 1 }, { 0, 1 },
        { 0, 0.5f } };
    return center(R(r.x + r.w * P_[i][0], r.y + r.h * P_[i][1], 0, 0), 9, 9);
}

static char tip_text[300];
static struct rect tip_mark, tip_clip;

static void draw_charts(struct ui *u, struct rect pane, double ox, double oy, bool live) {
    struct ws *w = W;
    for (int i = 0; i < w->nch; i++) {
        struct chart *k = w->ch[i];
        struct rect r = chart_rect(k, ox, oy);
        if (r.x > pane.x + pane.w || r.x + r.w < pane.x || r.y > pane.y + pane.h || r.y + r.h < pane.y) continue;
        bool on = i == picked_chart;
        shadow(u->c, r, 4, 6, 1, 0x1C000000);
        round_fill(u->c, r, 4, RGB(0xFFFFFF));
        chart_draw(u->c, b, k, r, Z, false);
        round_line(u->c, r, 4, on ? 1.5f : 1, on ? T.accent : RGB(0xD8DCE2));
        if (on)
            for (int g = 0; g < 8; g++) {
                struct rect h = grip(r, g);
                round_fill(u->c, h, 2.5f, RGB(0xFFFFFF));
                round_line(u->c, h, 2.5f, 1.5f, T.accent);
            }
        if (!live || !inside(pane, u->mx, u->my) || E.on) continue;
        int h = ui_hit(u, ui_id(u, "chart", i, 0), inset(r, on ? -5 : 0));
        int part = -1;
        if (on)
            for (int g = 0; g < 8; g++)
                if (inside(inset(grip(r, g), -2), u->mx, u->my)) part = g;
        if (h & H_HOVER && !D.k) {
            static const u8 C[8] = { CUR_NWSE, CUR_NS, CUR_NESW, CUR_EW, CUR_NWSE, CUR_NS, CUR_NESW, CUR_EW };
            u->cursor = part >= 0 ? C[part] : on ? CUR_MOVE : CUR_ARROW;
        }
        if (h & H_PRESS || (h & H_HOVER && u->rpressed)) {
            picked_chart = i;
            side = SIDE_CHART;
            O->take_focus = true;
            memset(&D, 0, sizeof(D));
            if (h & H_PRESS) {
                D.k = DR_CHART;
                D.part = part;
                D.c = i;
                D.x0 = u->mx;
                D.y0 = u->my;
                D.x = k->x;
                D.y = k->y;
                D.w = k->w;
                D.h = k->h;
            }
            u->again = true;
        }
        if (h & H_HOVER && u->rpressed) menu_open(u, "chart");
        if (h & H_HOVER && !D.k && part < 0 &&
            chart_tip(b, k, r, Z, u->mx, u->my, tip_text, sizeof(tip_text), &tip_mark))
            tip_clip = pane;
    }
}

static void draw_tip(struct ui *u) {
    if (!*tip_text) return;
    struct canvas *c = u->c;
    struct box o = clip_to(c, tip_clip);
    if (tip_mark.w > 0) round_fill(c, tip_mark, 3, 0x24000000);
    c->clip = o;
    float w = 0, h = 12;
    char t[300];
    snprintf(t, sizeof(t), "%s", tip_text);
    int n = 0;
    for (char *p = t, *e; p; p = e, n++) {
        e = strchr(p, '\n');
        if (e) *e++ = 0;
        w = MAX(w, text_w(n ? F_REG : F_BOLD, T.fs - 1, p));
        h += 17;
    }
    struct rect r = R(MIN(u->mx + 14, u->w - w - 26), u->my + 18 + h > u->h ? u->my - h - 8 : u->my + 18, w + 20, h);
    shadow(c, r, 6, 14, 4, 0x50000000);
    round_fill(c, r, 6, T.dark ? RGB(0x2A3142) : RGB(0xFFFFFF));
    round_line(c, r, 6, 1, T.line);
    float y = r.y + 6;
    snprintf(t, sizeof(t), "%s", tip_text);
    n = 0;
    for (char *p = t, *e; p; p = e, n++) {
        e = strchr(p, '\n');
        if (e) *e++ = 0;
        text(c, n ? F_REG : F_BOLD, T.fs - 1, r.x + 10, y, p, n ? T.dim : T.text);
        y += 17;
    }
    *tip_text = 0;
}

static void reveal_cell(void) {
    struct ws *w = W;
    int r = w->ar, c = w->ac;
    if (E.on && b->cur == E.sh && !E.point) {
        r = E.r;
        c = E.c;
    } else if (E.on && E.point) {
        r = E.qr;
        c = E.qc;
    }
    double H = grid.h / Z, V = grid.w / Z, fy = row_y(w->fr), fx = col_x(w->fc);
    if (r >= MAXROW - 1 && w->cr != r) r = -1;
    if (c >= MAXCOL - 1 && w->cc != c) c = -1;
    if (r >= w->fr) {
        struct area j = join_or(w, r, 0);
        (void)j;
        double y0 = row_y(r), y1 = MIN(row_y(r + 1), y0 + H - fy);
        if (y0 < fy + want_y) want_y = y0 - fy;
        else if (y1 > want_y + H) want_y = y1 - H;
    }
    if (c >= w->fc) {
        double x0 = col_x(c), x1 = MIN(col_x(c + 1), x0 + V - fx);
        if (x0 < fx + want_x) want_x = x0 - fx;
        else if (x1 > want_x + V) want_x = x1 - V;
    }
}

static const char *CELL_MENU =
    "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|Paste only the values\tCtrl+Shift+V|Paste only the look|Paste turned round|-|plus:Insert rows above|plus:Insert columns before|trash:Delete rows|trash:Delete columns|-|eraser:Clear the contents\tDel|Clear the look|-|sliders:Format…\tCtrl+1|chart:Chart";
static const int CELL_X[] = { X_CUT, X_COPY, X_PASTE, X_VALUES, X_LOOK, X_TURN, 0, X_ROWS_IN, X_COLS_IN, X_ROWS_OUT,
    X_COLS_OUT, 0, X_CLEAR, X_CLEAR_LOOK, 0, X_FORMAT, X_CHART };
static const char *ROW_MENU =
    "cut:Cut|copy:Copy|paste:Paste|-|plus:Insert rows above|trash:Delete rows|eraser:Clear the contents|-|ruler:Height…|As high as the text|eye-off:Hide|eye:Show hidden rows";
static const int ROW_X[] = { X_CUT, X_COPY, X_PASTE, 0, X_ROWS_IN, X_ROWS_OUT, X_CLEAR, 0, X_HEIGHT, X_FIT_R, X_HIDE_R,
    X_SHOW_R };
static const char *COL_MENU =
    "cut:Cut|copy:Copy|paste:Paste|-|plus:Insert columns before|trash:Delete columns|eraser:Clear the contents|-|ruler:Width…|As wide as the text|eye-off:Hide|eye:Show hidden columns|-|sort:Sort upwards|Sort downwards";
static const int COL_X[] = { X_CUT, X_COPY, X_PASTE, 0, X_COLS_IN, X_COLS_OUT, X_CLEAR, 0, X_WIDTH, X_FIT_C, X_HIDE_C,
    X_SHOW_C, 0, X_SORT_UP, X_SORT_DOWN };

static void heads(struct ui *u, struct rect top, struct rect left) {
    struct ws *w = W;
    struct area g = sel();
    color base = T.side, on = mix(T.side, T.accent, 0.22f);
    float fs = T.fs - 1.5f;
    u64 ct = ui_id(u, "columns", 0, 0), rt = ui_id(u, "rows", 0, 0);
    int hc = ui_hit(u, ct, top), hr = ui_hit(u, rt, left);
    struct canvas *k = u->c;
    fill(k, top, base);
    fill(k, left, base);
    int size_c = -1, size_r = -1;
    if (hc & H_HOVER && !D.k) {
        int c = col_under(u->mx);
        struct rect q = spot(one(0, c));
        if (u->mx > q.x + q.w - 5) size_c = c;
        else if (u->mx < q.x + 5 && c) { size_c = c - 1; }
        if (size_c >= 0) u->cursor = CUR_EW;
    }
    if (hr & H_HOVER && !D.k) {
        int r = row_under(u->my);
        struct rect q = spot(one(r, 0));
        if (u->my > q.y + q.h - 4) size_r = r;
        else if (u->my < q.y + 4 && r) size_r = r - 1;
        if (size_r >= 0) u->cursor = CUR_NS;
    }
    for (int p = 0; p < 2; p++) {
        float a = p ? grid.x + FX : grid.x, z = p ? grid.x + grid.w : grid.x + FX;
        if (z <= a) continue;
        struct box o = clip_to(k, R(a, top.y, z - a, top.h));
        for (int c = col_under(a + 0.01f); c < MAXCOL; c++) {
            struct rect q = spot(one(0, c));
            if (q.x >= z) break;
            if (q.w <= 0) continue;
            bool in = c >= g.c0 && c <= g.c1;
            q = R(q.x, top.y, q.w, top.h);
            if (in) fill(k, q, on);
            char n[8];
            col_name(n, c);
            text_in(k, q, A_CENTER, in ? F_BOLD : F_REG, fs, n, in ? T.text : T.dim);
            fill(k, R(q.x + q.w - 1 / k->s, q.y + 4, 1 / k->s, q.h - 8), T.line);
        }
        k->clip = o;
    }
    for (int p = 0; p < 2; p++) {
        float a = p ? grid.y + FY : grid.y, z = p ? grid.y + grid.h : grid.y + FY;
        if (z <= a) continue;
        struct box o = clip_to(k, R(left.x, a, left.w, z - a));
        for (int r = row_under(a + 0.01f); r < MAXROW; r++) {
            struct rect q = spot(one(r, 0));
            if (q.y >= z) break;
            if (q.h <= 0) continue;
            bool in = r >= g.r0 && r <= g.r1;
            q = R(left.x, q.y, left.w, q.h);
            if (in) fill(k, q, on);
            text_in(k, inset2(q, 3, 0), A_CENTER, in ? F_BOLD : F_REG, MIN(fs, q.h * 0.75f), sfmt("%d", r + 1),
                in ? T.text
                    : w->nflt && r < w->nrow && r > w->filter.r0 && r <= w->filter.r1 ? T.accent
                                                                                      : T.dim);
            fill(k, R(q.x + 4, q.y + q.h - 1 / k->s, q.w - 8, 1 / k->s), T.line);
        }
        k->clip = o;
    }
    fill(k, R(top.x, top.y + top.h - 1 / k->s, top.w, 1 / k->s), T.line);
    fill(k, R(left.x + left.w - 1 / k->s, left.y, 1 / k->s, left.h), T.line);
    if ((hc | hr) & H_PRESS && (E.on ? !ref_spot() : true)) {
        if (!commit()) return;
        memset(&D, 0, sizeof(D));
        O->take_focus = true;
        bool sh = u->mods & M_SHIFT;
        if (hc & H_PRESS) {
            int c = col_under(u->mx);
            if (size_c >= 0) {
                if (hc & H_DBL) {
                    if (whole_c(g) && size_c >= g.c0 && size_c <= g.c1) do_it(u, X_FIT_C);
                    else {
                        struct area s = { w->cr, w->cc, w->ar, w->ac };
                        pick_area((struct area){ 0, size_c, MAXROW - 1, size_c });
                        fit_span(false);
                        W->cr = s.r0;
                        W->cc = s.c0;
                        W->ar = s.r1;
                        W->ac = s.c1;
                    }
                } else {
                    D.k = DR_WIDTH;
                    D.c = size_c;
                    D.x0 = u->mx;
                    D.w = (col_x(size_c + 1) - col_x(size_c));
                }
            } else {
                D.k = DR_COLS;
                if (!sh) {
                    go(0, c, false);
                    w->cr = 0;
                    w->cc = c;
                }
                w->ar = MAXROW - 1;
                w->ac = c;
                w->cr = 0;
                reveal = false;
            }
        } else {
            int r = row_under(u->my);
            if (size_r >= 0) {
                if (hr & H_DBL) {
                    struct area s = { w->cr, w->cc, w->ar, w->ac };
                    if (!(whole_r(g) && size_r >= g.r0 && size_r <= g.r1))
                        pick_area((struct area){ size_r, 0, size_r, MAXCOL - 1 });
                    fit_span(true);
                    W->cr = s.r0;
                    W->cc = s.c0;
                    W->ar = s.r1;
                    W->ac = s.c1;
                } else {
                    D.k = DR_HEIGHT;
                    D.r = size_r;
                    D.y0 = u->my;
                    D.h = row_y(size_r + 1) - row_y(size_r);
                }
            } else {
                D.k = DR_ROWS;
                if (!sh) {
                    go(r, 0, false);
                    w->cr = r;
                    w->cc = 0;
                }
                w->ar = r;
                w->ac = MAXCOL - 1;
                w->cc = 0;
                reveal = false;
            }
        }
        u->again = true;
    } else if ((hc | hr) & H_PRESS) {
        int c = col_under(u->mx), r = row_under(u->my);
        memset(&D, 0, sizeof(D));
        D.k = DR_POINT;
        D.part = hc & H_PRESS ? 1 : 2;
        if (hc & H_PRESS) point_to(0, c, MAXROW - 1, c);
        else point_to(r, 0, r, MAXCOL - 1);
        O->take_focus = true;
    }
    if (u->rpressed && (hc | hr) & H_HOVER && u->layer >= u->top_layer && commit()) {
        if (hc & H_HOVER) {
            int c = col_under(u->mx);
            if (!(whole_c(g) && c >= g.c0 && c <= g.c1)) {
                go(0, c, false);
                w->cr = 0;
                w->ar = MAXROW - 1;
                reveal = false;
            }
            menu_open(u, "cols");
        } else {
            int r = row_under(u->my);
            if (!(whole_r(g) && r >= g.r0 && r <= g.r1)) {
                go(r, 0, false);
                w->cc = 0;
                w->ac = MAXCOL - 1;
                reveal = false;
            }
            menu_open(u, "rows");
        }
        O->take_focus = true;
    }
}

static void drag(struct ui *u) {
    if (!D.k) return;
    struct ws *w = W;
    int r = row_under(u->my), c = col_under(u->mx);
    bool cells =
        D.k == DR_CELLS || D.k == DR_COLS || D.k == DR_ROWS || D.k == DR_FILL || D.k == DR_CARRY || D.k == DR_POINT;
    if (hypotf(u->mx - u->press_x, u->my - u->press_y) > 3) D.moved = true;
    if (cells && u->down) {
        float dy = u->my > grid.y + grid.h                     ? u->my - grid.y - grid.h
            : u->my < grid.y + FY && w->sy > 0 && D.r >= w->fr ? u->my - grid.y - FY
                                                               : 0,
              dx = u->mx > grid.x + grid.w                     ? u->mx - grid.x - grid.w
            : u->mx < grid.x + FX && w->sx > 0 && D.c >= w->fc ? u->mx - grid.x - FX
                                                               : 0;
        if (D.k == DR_COLS || D.part == 1) dy = 0;
        if (D.k == DR_ROWS || D.part == 2) dx = 0;
        if ((dx || dy) && D.moved) {
            want_y = MAX(0, want_y + clampf(dy, -60, 60) * 0.35f / Z);
            want_x = MAX(0, want_x + clampf(dx, -60, 60) * 0.35f / Z);
            ui_wake(u, 0.02);
        }
        r = row_under(MIN(u->my, grid.y + grid.h - 1));
        c = col_under(MIN(u->mx, grid.x + grid.w - 1));
    }
    switch (D.k) {
    case DR_CELLS:
        if (D.moved) {
            w->ar = r;
            w->ac = c;
        }
        break;
    case DR_COLS:
        if (D.moved) {
            w->ac = c;
            w->ar = MAXROW - 1;
        }
        break;
    case DR_ROWS:
        if (D.moved) {
            w->ar = r;
            w->ac = MAXCOL - 1;
        }
        break;
    case DR_POINT:
        if (D.moved) {
            if (D.part == 1) point_to(0, E.pc, MAXROW - 1, c);
            else if (D.part == 2) point_to(E.pr, 0, r, MAXCOL - 1);
            else point_to(E.pr, E.pc, r, c);
        }
        break;
    case DR_FILL:
    case DR_CARRY:
        D.tr = r;
        D.tc = c;
        break;
    case DR_WIDTH: {
        u->cursor = CUR_EW;
        if (!D.moved && fabsf(u->mx - D.x0) < 1) break;
        if (!D.part) {
            begin(NULL);
            D.part = 1;
        }
        float v = D.w + (u->mx - D.x0) / Z;
        v = v < 3 ? 0 : clampf(v, 6, 1000);
        struct area g = sel();
        bool all = whole_c(g) && D.c >= g.c0 && D.c <= g.c1;
        for (int i = all ? g.c0 : D.c; i <= (all ? MIN(g.c1, g.c0 + 2000) : D.c); i++) {
            struct wcol *q = own_col(i);
            q->hidden = !v;
            if (v) q->w = v;
        }
        pos_dirty();
        break;
    }
    case DR_HEIGHT: {
        u->cursor = CUR_NS;
        if (!D.moved && fabsf(u->my - D.y0) < 1) break;
        if (!D.part) {
            begin(NULL);
            D.part = 1;
        }
        float v = D.h + (u->my - D.y0) / Z;
        v = v < 3 ? 0 : clampf(v, 6, 800);
        struct area g = sel();
        bool all = whole_r(g) && D.r >= g.r0 && D.r <= g.r1;
        struct ws *o = own_ws(b, b->cur);
        for (int i = all ? g.r0 : D.r; i <= (all ? MIN(g.r1, g.r0 + 20000) : D.r); i++) {
            struct wrow *q = own_row(o, i);
            q->hidden = !v;
            if (v) q->h = v;
        }
        pos_dirty();
        break;
    }
    case DR_CHART: {
        if (!D.moved || D.c >= w->nch) break;
        if (!D.tr) {
            begin(NULL);
            D.tr = 1;
        }
        struct chart *k = own_chart(D.c);
        float dx = (u->mx - D.x0) / Z, dy = (u->my - D.y0) / Z;
        int p = D.part;
        if (p < 0) {
            k->x = MAX(0, D.x + dx);
            k->y = MAX(0, D.y + dy);
            u->cursor = CUR_MOVE;
        } else {
            float x0 = D.x, y0 = D.y, x1 = D.x + D.w, y1 = D.y + D.h;
            if (p == 0 || p == 6 || p == 7) x0 = clampf(x0 + dx, 0, x1 - 90);
            if (p >= 2 && p <= 4) x1 = MAX(x0 + 90, x1 + dx);
            if (p <= 2) y0 = clampf(y0 + dy, 0, y1 - 70);
            if (p >= 4 && p <= 6) y1 = MAX(y0 + 70, y1 + dy);
            k->x = x0;
            k->y = y0;
            k->w = x1 - x0;
            k->h = y1 - y0;
        }
        break;
    }
    }
    if (u->down) return;
    int k = D.k;
    struct area g = sel();
    D.k = DR_NONE;
    u->again = true;
    if (k == DR_FILL && D.moved) {
        struct area t = g;
        int up = g.r0 - D.tr, dn = D.tr - g.r1, le = g.c0 - D.tc, ri = D.tc - g.c1, m = MAX(MAX(up, dn), MAX(le, ri));
        if (m > 0) {
            if (m == dn) t.r1 = D.tr;
            else if (m == ri) t.c1 = D.tc;
            else if (m == up) t.r0 = D.tr;
            else t.c0 = D.tc;
            begin(NULL);
            area_fill(b, b->cur, g, t);
            if (W->nflt) filter_run(b, b->cur);
            pick_area(t);
        }
    }
    if (k == DR_CARRY && D.moved) {
        int nr = g.r0 + D.tr - D.r, nc = g.c0 + D.tc - D.c;
        nr = MAX(0, nr);
        nc = MAX(0, nc);
        if (whole_c(g)) nr = 0;
        if (whole_r(g)) nc = 0;
        if (nr != g.r0 || nc != g.c0) {
            begin(NULL);
            area_carry(b, b->cur, nr, nc, b->cur, g);
            int h = g.r1 - g.r0, n = g.c1 - g.c0;
            pick_area((struct area){ nr, nc, MIN(MAXROW - 1, nr + h), MIN(MAXCOL - 1, nc + n) });
            if (W->nflt) filter_run(b, b->cur);
        }
    }
    if (k == DR_POINT) O->take_focus = true;
}

static struct area fill_goal(struct area g) {
    int up = g.r0 - D.tr, dn = D.tr - g.r1, le = g.c0 - D.tc, ri = D.tc - g.c1, m = MAX(MAX(up, dn), MAX(le, ri));
    if (m <= 0) return g;
    if (m == dn) g.r1 = D.tr;
    else if (m == ri) g.c1 = D.tc;
    else if (m == up) g.r0 = D.tr;
    else g.c0 = D.tc;
    return g;
}

static void open_filter(int col, struct rect at);

static void editor(struct ui *u) {  // the cell that is being typed into, and help for formulas
    struct area j = join_or(W, E.r, E.c);
    struct xf q = b->xf[xf_at(b->s[E.sh], E.r, E.c)];
    float size;
    int f = cell_face(b, &q, &size);
    size *= Z;
    struct rect r = R(0, 0, 0, 0);
    struct canvas *c = u->c;
    if (b->cur == E.sh) {
        r = spot(j);
        int lines = 1;
        float w = 0;
        for (const char *p = E.t; p;) {
            const char *e = strchr(p, '\n');
            w = MAX(w, text_wn(f, size, p, e ? e - p : strlen(p)));
            if (e) lines++;
            p = e ? e + 1 : NULL;
        }
        float room = grid.x + grid.w - r.x - 4;
        r.w = clampf(w + 14, r.w, MAX(room, r.w));
        r.h = MAX(r.h, lines * line_h(f, size) + 4);
        struct box o = clip_to(c, grid);
        shadow(c, r, 2, 10, 2, 0x50000000);
        fill(c, r, q.bg ? q.bg : RGB(0xFFFFFF));
        outline_of(c, r, 2, T.accent, false, 0);
        c->clip = o;
        o = clip_to(c, grid);
        u64 id = ptr_id(u, &E.sx);
        int h = inside(grid, u->mx, u->my) || u->active == id ? ui_hit(u, id, r) : 0;
        if (h & H_HOVER) u->cursor = CUR_TEXT;
        if (h & H_PRESS) {
            E.bar = false;
            O->take_focus = true;
        }
        ed_mouse(u, r, f, size, false, E.sx, h);
        ed_draw(u, r, f, size, false, !E.bar, &E.sx, q.col ? q.col : RGB(0x14171F), false);
        c->clip = o;
    } else r = R(grid.x + 60, grid.y - 23, 200, 23);
    if (E.bar) r = R(grid.x + 120, grid.y - 24, 200, 0);
    E.box = r;
    struct hint h;
    hints(&h);
    float y = r.y + r.h + 6;
    if (h.n) {
        int n = MIN(h.n, 8), first = CLAMP(E.pick - 6, 0, MAX(0, h.n - 8));
        struct rect k = R(clampf(r.x, 6, MAX(6, u->w - 446)), y, MIN(440, u->w - 12), n * 25 + 8);
        if (k.y + k.h > u->h - 6) k.y = r.y - k.h - 6;
        shadow(c, k, 8, 20, 6, 0x50000000);
        round_fill(c, k, 8, T.dark ? T.card : RGB(0xFFFFFF));
        round_line(c, k, 8, 1, T.line);
        for (int i = 0; i < n; i++) {
            int p = first + i;
            struct rect l = R(k.x + 4, k.y + 4 + i * 25, k.w - 8, 25);
            int s = ui_hit(u, ui_id(u, "hint", i, 1), l);
            if (p == E.pick) round_fill(c, l, 5, alpha(T.accent, 0.2f));
            else if (s & H_HOVER) round_fill(c, l, 5, T.hover);
            float w = text_in(c, inset2(l, 8, 0), A_LEFT, F_MED, T.fs, h.name[p], T.text);
            text_in(c, R(l.x + MAX(w + 24, 120), l.y, l.w - MAX(w + 24, 120) - 8, l.h), A_LEFT, F_REG, T.fs - 1,
                h.about[p], T.dim);
            if (s & H_PRESS) {
                E.pick = p;
                take_hint(&h);
                O->take_focus = true;
                u->again = true;
            }
        }
        return;
    }
    if (*E.t != '=') return;
    struct {
        const struct func *f;
        int arg;
    } st[40];
    int d = 0, at = 1;
    struct tok t;
    for (;;) {
        int e = fm_tok(E.t, at, &t);
        if (t.t == TK_END || t.t == TK_BAD || t.a >= E.cur) break;
        if (t.t == TK_FUNC && d < 40) {
            st[d].f = func_find(E.t + t.a, t.b - t.a);
            st[d++].arg = 0;
            fm_tok(E.t, e, &t);
            at = t.b;
            if (at > E.cur) {
                d--;
                break;
            }
            continue;
        }
        if (t.t == TK_OP && t.op == '(' && d < 40) {
            st[d].f = NULL;
            st[d++].arg = 0;
        }
        if (t.t == TK_OP && t.op == ')' && d && t.b <= E.cur) d--;
        if (t.t == TK_OP && t.op == ',' && d) st[d - 1].arg++;
        at = MAX(e, at + 1);
    }
    while (d && !st[d - 1].f) d--;
    if (!d) return;
    const struct func *fn = st[d - 1].f;
    float w = text_w(F_BOLD, T.fs, fn->name) + text_w(F_MED, T.fs, fn->args) + 40,
          aw = text_w(F_REG, T.fs - 1, fn->about) + 24;
    struct rect k = R(0, y, MIN(MAX(w, aw), u->w - 12), 46);
    k.x = clampf(r.x, 6, MAX(6, u->w - k.w - 6));
    if (k.y + k.h > u->h - 6) k.y = r.y - k.h - 6;
    shadow(c, k, 8, 18, 5, 0x48000000);
    round_fill(c, k, 8, T.dark ? T.card : RGB(0xFFFFFF));
    round_line(c, k, 8, 1, T.line);
    float x = k.x + 12;
    x += text(c, F_BOLD, T.fs, x, k.y + 6, fn->name, T.accent);
    x += text(c, F_REG, T.fs, x, k.y + 6, "(", T.text);
    int a = 0, na = 1;
    for (const char *p = fn->args; *p; p++) na += *p == ',';
    bool more = strstr(fn->args, "…") != NULL;
    for (const char *p = fn->args; *p; a++) {
        int l = strcspn(p, ",");
        bool on = a == st[d - 1].arg || (more && a == na - 1 && st[d - 1].arg > a);
        x += text_n(c, on ? F_BOLD : F_REG, T.fs, x, k.y + 6, p, l, on ? T.text : T.dim);
        p += l;
        if (*p) {
            x += text(c, F_REG, T.fs, x, k.y + 6, ",", T.dim);
            p++;
        }
    }
    text(c, F_REG, T.fs, x, k.y + 6, ")", T.text);
    text_in(c, R(k.x + 12, k.y + 24, k.w - 24, 18), A_LEFT, F_REG, T.fs - 1, fn->about, T.dim);
}

static void bar_of(struct ui *u, struct rect r, float *want, double view, double total, bool across, const char *id) {
    fill(u->c, r, T.side);
    double max = total - view;
    if (max <= 0) return;
    float len = across ? r.w : r.h, k = MAX(30, len * view / total), at = (len - k) * clampf(*want / max, 0, 1);
    static float hold;
    int h = ui_hit(u, ui_id(u, id, 0, 0), r);
    float m = across ? u->mx - r.x : u->my - r.y;
    if (h & H_PRESS) hold = m >= at && m <= at + k ? m - at : k / 2;
    if (h & H_DOWN) {
        *want = clampf((m - hold) / MAX(1, len - k), 0, 1) * max;
        if (across) W->sx = *want;
        else W->sy = *want;
        u->again |= u->dx || u->dy || h & H_PRESS;
        at = (len - k) * clampf(*want / max, 0, 1);
    }
    struct rect t = across ? R(r.x + at, r.y + 3, k, r.h - 6) : R(r.x + 3, r.y + at, r.w - 6, k);
    round_fill(u->c, t, 3, alpha(T.dim, h & H_DOWN ? 0.8f : h & H_HOVER ? 0.6f : 0.35f));
}

static void grid_keys(struct ui *u) {
    int k = u->key;
    if (!k || u->key_used || u->pop.id) return;
    bool sh = u->mods & M_SHIFT, ctl = u->mods & M_CTRL, alt = u->mods & M_ALT;
    u32 ch = u->ch;
    struct ws *w = W;
    if (E.on) {
        if (ed_key(u)) u->again = true;
        return;
    }
    u->key_used = u->again = true;
    if (picked_chart >= 0) {
        int dx = k == KEY_RIGHT ? 1 : k == KEY_LEFT ? -1 : 0, dy = k == KEY_DOWN ? 1 : k == KEY_UP ? -1 : 0;
        if (k == KEY_DELETE || k == KEY_BACKSPACE) {
            drop_chart(picked_chart);
            return;
        }
        if (k == KEY_ESC) {
            picked_chart = -1;
            side = SIDE_NONE;
            return;
        }
        if (dx || dy) {
            begin(&picked_chart);
            struct chart *q = own_chart(picked_chart);
            q->x = MAX(0, q->x + dx * (sh ? 10 : 2));
            q->y = MAX(0, q->y + dy * (sh ? 10 : 2));
            return;
        }
    }
    int page = MAX(1, (int)((grid.h - FY) / Z / w->dh) - 1);
    switch (k) {
    case KEY_UP: step(-1, 0, sh, ctl); return;
    case KEY_DOWN:
        if (alt && w->filtering && w->cr == w->filter.r0) {
            open_filter(w->cc, spot(one(w->cr, w->cc)));
            return;
        }
        step(1, 0, sh, ctl);
        return;
    case KEY_LEFT: step(0, -1, sh, ctl); return;
    case KEY_RIGHT: step(0, 1, sh, ctl); return;
    case KEY_HOME:
        if (ctl) go(w->fr, w->fc, sh);
        else go(sh ? w->ar : w->cr, w->fc && w->cc > w->fc ? w->fc : 0, sh);
        return;
    case KEY_END: {
        struct area a = area_used(w);
        if (ctl) go(MAX(a.r1, 0), MAX(a.c1, 0), sh);
        else {
            int r = sh ? w->ar : w->cr, c = 0;
            if (r < w->nrow && w->row[r])
                for (int i = 0; i < w->row[r]->n; i++)
                    if (w->row[r]->c[i].t != V_NONE) c = w->row[r]->c[i].col;
            go(r, c, sh);
        }
        return;
    }
    case KEY_PGDN:
    case KEY_PGUP: {
        int d = k == KEY_PGDN ? 1 : -1;
        if (ctl) {
            int s = b->cur;
            do s = (s + d + b->ns) % b->ns;
            while (b->s[s]->hidden && s != b->cur);
            b->cur = s;
            reveal = false;
            picked_chart = -1;
            if (side == SIDE_CHART) side = SIDE_NONE;
            return;
        }
        int r = sh ? w->ar : w->cr;
        double y = row_y(r) + d * page * w->dh;
        go(d > 0 ? MAX(r + 1, row_at(y)) : row_at(MAX(0, y)), sh ? w->ac : w->cc, sh);
        want_y = MAX(0, want_y + d * page * w->dh);
        return;
    }
    case KEY_ENTER:
    case KEY_KPENTER:
        if (many()) next_in(sh ? -1 : 1, false);
        else {
            int c = tab_c;
            step(sh ? -1 : 1, 0, false, false);
            if (c >= 0) W->cc = W->ac = c;
        }
        return;
    case KEY_TAB:
        if (many()) next_in(sh ? -1 : 1, true);
        else {
            int c = tab_c >= 0 ? tab_c : w->cc;
            step(0, sh ? -1 : 1, false, false);
            tab_c = c;
        }
        return;
    case KEY_F2: ed_start(NULL, false); return;
    case KEY_DELETE: do_it(u, X_CLEAR); return;
    case KEY_BACKSPACE: ed_start("", false); return;
    case KEY_ESC:
        if (K.w) forget_copy();
        else if (many()) go(w->cr, w->cc, false);
        else u->key_used = u->again = false;
        return;
    case KEY_F9: do_it(u, X_COUNT_AGAIN); return;
    }
    if (k == KEY_SPACE && (ctl || sh)) {
        struct area g = sel();
        if (ctl) {
            w->cr = 0;
            w->ar = MAXROW - 1;
            w->cc = g.c0;
            w->ac = g.c1;
        } else {
            w->cc = 0;
            w->ac = MAXCOL - 1;
            w->cr = g.r0;
            w->ar = g.r1;
        }
        return;
    }
    if (alt && ch == '=') {
        do_it(u, X_SUM);
        return;
    }
    if (ctl && !alt && ch && ch < 128) {
        struct xf x = now_xf();
        static const struct {
            char c;
            bool sh;
            int x;
        } T_[] = { { 'x', 0, X_CUT }, { 'c', 0, X_COPY }, { 'v', 0, X_PASTE }, { 'v', 1, X_VALUES }, { 'z', 0, X_UNDO },
            { 'z', 1, X_REDO }, { 'y', 0, X_REDO }, { 'b', 0, X_BOLD }, { 'i', 0, X_ITALIC }, { 'u', 0, X_UNDER },
            { '5', 0, X_STRIKE }, { 'd', 0, X_DOWN }, { 'r', 1, X_RIGHT }, { 'a', 0, X_ALL }, { 'l', 1, X_FILTER },
            { '1', 0, X_FORMAT }, { ';', 0, X_DATE }, { ':', 1, X_TIME } };
        for (int i = 0; i < LEN(T_); i++)
            if (tolower(ch) == T_[i].c && sh == T_[i].sh) {
                do_it(u, T_[i].x);
                return;
            }
        if (!sh && strchr("ler", tolower(ch))) {
            int a = tolower(ch) == 'l' ? CA_LEFT : tolower(ch) == 'e' ? CA_CENTER : CA_RIGHT;
            x.align = x.align == a ? 0 : a;
            look(XF_ALIGN, x, 0);
            return;
        }
        int f = ch == '!' ? NF_NUMBER
            : ch == '$'   ? NF_MONEY
            : ch == '%'   ? NF_PERCENT
            : ch == '#'   ? NF_DATE
            : ch == '@'   ? NF_TIME
            : ch == '~'   ? NF_GENERAL
                          : -1;
        if (f >= 0) {
            set_fmt(fmt_of(f));
            return;
        }
    }
    if (ch >= 32 && ch != 127 && !ctl && !alt && !(u->mods & M_SUPER)) {
        char s[8];
        s[utf8_put(s, ch)] = 0;
        ed_start("", false);
        ed_put(s, -1);
        return;
    }
    u->key_used = u->again = false;
}

static void table(struct ui *u, struct rect r) {
    struct ws *w = W;
    static u32 of_id = ~0u;
    static int of_cur = -1;
    static struct book *of_b;
    if (of_cur != b->cur || of_b != b) {
        want_x = w->sx;
        want_y = w->sy;
        of_cur = b->cur;
        of_b = b;
        of_id = b->id;
        E.sx = 0;
    }
    if (u->mods & M_CTRL && u->wheel && inside(r, u->mx, u->my) && u->layer >= u->top_layer) {
        int n = wheel_steps(u, 1);
        if (n) set_zoom(w->zoom * powf(1.1f, -n));
    }
    pos_ready(b, b->cur);
    Z = w->zoom * 4 / 3;
    const float SB = 13, HH = 23;
    int low = row_at((want_y + row_y(w->fr)) + r.h / Z);
    float hw = MAX(34, text_w(F_BOLD, T.fs - 1.5f, sfmt("%d", low + 1)) + 14);
    struct rect hb = cut_bottom(&r, SB), vb = cut_right(&r, SB), top = cut_top(&r, HH), left = cut_left(&r, hw);
    struct rect corner = cut_left(&top, hw);
    grid = r;
    vb.y += HH;
    vb.h -= HH;
    cut_right(&hb, SB);
    hb.x += hw;
    hb.w -= hw;
    fill(u->c, R(corner.x, hb.y, u->w - corner.x, SB), T.side);
    fill(u->c, R(vb.x, corner.y, SB, HH), T.side);
    if (w->fr && row_y(w->fr) * Z > r.h - 40) FY = 0;
    else FY = row_y(w->fr) * Z;
    if (w->fc && col_x(w->fc) * Z > r.w - 40) FX = 0;
    else FX = col_x(w->fc) * Z;
    if (reveal) {
        reveal = false;
        reveal_cell();
        u->again = true;
    }
    if (inside(R(left.x, top.y, left.w + top.w, top.h + left.h), u->mx, u->my) && u->layer >= u->top_layer) {
        if (u->wheel) {
            if (u->mods & M_SHIFT) want_x += u->wheel * 60 / Z;
            else want_y += u->wheel * 60 / Z;
            u->wheel = 0;
            u->again = true;
        }
        if (u->wheel_x) {
            want_x += u->wheel_x * 50 / Z;
            u->wheel_x = 0;
            u->again = true;
        }
    }
    double H = r.h / Z, V = r.w / Z, fy = row_y(w->fr), fx = col_x(w->fc);
    struct area used = area_used(w);
    double th = row_y(used.r1 + 1), tw = col_x(MAX(used.c1, 0) + 1);
    for (int i = 0; i < w->nch; i++) {
        th = MAX(th, w->ch[i]->y + w->ch[i]->h);
        tw = MAX(tw, w->ch[i]->x + w->ch[i]->w);
    }
    want_y = clampf(want_y, 0, MAX(0, row_y(MAXROW) - H));
    want_x = clampf(want_x, 0, MAX(0, col_x(MAXCOL) - V));
    th = MAX(th + H * 0.6, want_y + H);
    tw = MAX(tw + V * 0.5, want_x + V);
    for (int i = 0; i < 2; i++) {
        float *at = i ? &w->sx : &w->sy, to = i ? want_x : want_y, d = to - *at;
        if (d && P.anim && !headless && fabsf(d) * Z > 1 && fabsf(d) * Z < 4000) {
            *at += d * 0.35f;
            ui_wake(u, 0.016);
        } else *at = to;
    }
    u64 id = grid_id(u);
    if (O->take_focus && u->layer >= u->top_layer) {
        u->focus = id;
        O->take_focus = false;
    }
    bool foc = text_focus(u, id);
    if (E.on && !foc && u->focus && u->layer >= u->top_layer && !O->take_focus && !DL.open) {
        if (!commit()) {
            u->focus = id;
            foc = true;
        }
        w = W;
    }
    int h = ui_hit(u, id, r);
    heads(u, top, left);
    w = W;
    pos_ready(b, b->cur);
    if (ui_hit(u, ui_id(u, "corner", 0, 0), corner) & H_PRESS && commit()) {
        pick_area((struct area){ 0, 0, MAXROW - 1, MAXCOL - 1 });
        O->take_focus = true;
    }
    fill(u->c, corner, T.side);
    p_begin(u->c);
    p_move(corner.x + corner.w - 5, corner.y + 8);
    p_line(corner.x + corner.w - 5, corner.y + corner.h - 5);
    p_line(corner.x + corner.w - 15, corner.y + corner.h - 5);
    p_close();
    p_fill(alpha(T.dim, 0.5f));
    // pressing
    struct area g = sel();
    struct rect sr = spot(g);
    bool bigsel = whole_c(g) || whole_r(g);
    struct rect knob = R(sr.x + sr.w - 5, sr.y + sr.h - 5, 10, 10);
    bool on_knob = !E.on && !bigsel && picked_chart < 0 && inside(knob, u->mx, u->my),
         on_edge = !E.on && !on_knob && picked_chart < 0 && inside(inset(sr, -3), u->mx, u->my) &&
        !inside(inset(sr, 3), u->mx, u->my) && inside(r, u->mx, u->my) && !(sr.w < 10 || sr.h < 10);
    if (h & H_HOVER && !D.k) u->cursor = on_knob ? CUR_CROSS : on_edge ? CUR_MOVE : CUR_ARROW;
    if (h & H_PRESS) {
        int y = row_under(u->my), x = col_under(u->mx);
        O->take_focus = true;
        memset(&D, 0, sizeof(D));
        D.r = y;
        D.c = x;
        if (E.on && ref_spot()) {
            if (u->mods & M_SHIFT && E.point) point_to(E.pr, E.pc, y, x);
            else point_to(y, x, y, x);
            D.k = DR_POINT;
        } else if (commit()) {
            w = W;
            if (on_knob && !(h & H_DBL)) {
                D.k = DR_FILL;
                D.tr = g.r1;
                D.tc = g.c1;
            } else if (on_knob) {
                int e = g.r1, c = g.c0 > 0 && full(g.r1 + 1, g.c0 - 1) ? g.c0 - 1 : g.c1 + 1;
                while (full(e + 1, c)) e++;
                if (e > g.r1) {
                    struct area t = g;
                    t.r1 = e;
                    begin(NULL);
                    area_fill(b, b->cur, g, t);
                    pick_area(t);
                }
            } else if (on_edge && !(h & H_DBL)) {
                D.k = DR_CARRY;
                D.r = D.tr = CLAMP(y, g.r0, g.r1);
                D.c = D.tc = CLAMP(x, g.c0, g.c1);
            } else if (h & H_DBL) {
                go(y, x, false);
                ed_start(NULL, false);
            } else {
                go(y, x, u->mods & M_SHIFT);
                reveal = false;
                D.k = DR_CELLS;
            }
        }
        u->again = true;
    }
    if (u->rpressed && h & H_HOVER && u->layer >= u->top_layer && commit()) {
        int y = row_under(u->my), x = col_under(u->mx);
        w = W;
        if (y < g.r0 || y > g.r1 || x < g.c0 || x > g.c1) {
            go(y, x, false);
            reveal = false;
        }
        O->take_focus = true;
        menu_open(u, "cells");
    }
    drag(u);
    w = W;
    pos_ready(b, b->cur);
    g = sel();
    sr = spot(g);
    if (foc) grid_keys(u);
    w = W;
    if (b->cur != of_cur) {
        want_x = w->sx;
        want_y = w->sy;
        of_cur = b->cur;
        u->again = true;
    }
    pos_ready(b, b->cur);
    g = sel();
    sr = spot(g);
    if (reveal) u->again = true;
    (void)of_id;
    // drawing: up to four parts, the frozen ones do not move
    struct refs q;
    refs_in(&q);
    struct area act = join_or(w, w->cr, w->cc);
    double t = fmod(u->t * 12, 8);
    fy = row_y(w->fr);
    fx = col_x(w->fc);
    (void)fx;
    (void)fy;
    for (int p = 3; p >= 0; p--) {
        bool rs = p & 1, cs = p & 2;
        struct rect k = R(cs ? r.x + FX : r.x, rs ? r.y + FY : r.y, cs ? r.w - FX : FX, rs ? r.h - FY : FY);
        if (k.w <= 0 || k.h <= 0) continue;
        double ox = r.x - (cs ? w->sx * Z : 0), oy = r.y - (rs ? w->sy * Z : 0);
        struct area v = { rs ? row_under(k.y + 0.01f) : 0, cs ? col_under(k.x + 0.01f) : 0,
            rs ? row_under(k.y + k.h) : w->fr - 1, cs ? col_under(k.x + k.w) : w->fc - 1 };
        struct box o = clip_to(u->c, k);
        cells_draw(u->c, b, b->cur, v, ox, oy, Z, 0, E.on && E.sh == b->cur ? E.r : -1, E.c);
        pos_ready(b, b->cur);
#define AT(a)                                                            \
    R(LIM2(ox + col_x((a).c0) * Z), LIM2(oy + row_y((a).r0) * Z),        \
        LIM2(ox + col_x((a).c1 + 1) * Z) - LIM2(ox + col_x((a).c0) * Z), \
        LIM2(oy + row_y((a).r1 + 1) * Z) - LIM2(oy + row_y((a).r0) * Z))
#define LIM2(x) ((float)MAX(-3000, MIN(9000, (double)(x))))
        if (w->filtering)
            for (int c = MAX(v.c0, w->filter.c0); c <= MIN(v.c1, w->filter.c1); c++)
                if (w->filter.r0 >= v.r0 && w->filter.r0 <= v.r1) {
                    struct rect a = AT(one(w->filter.r0, c));
                    if (a.w < 20) continue;
                    float s = MIN(17, a.h - 3);
                    struct rect e = R(a.x + a.w - s - 3, a.y + a.h - s - 2, s, s);
                    bool set = false;
                    for (int i = 0; i < w->nflt; i++) set |= w->flt[i].col == c;
                    int hh = inside(k, u->mx, u->my) && !E.on ? ui_hit(u, ui_id(u, "filter", c, 0), e) : 0;
                    round_fill(u->c, e, 3, set ? T.accent : hh & H_HOVER ? RGB(0xE8EBF0) : RGB(0xFFFFFF));
                    round_line(u->c, e, 3, 1, set ? T.accent : RGB(0xB9C0CC));
                    icon(u->c, set ? "filter" : "chevron-down", center(e, s - 5, s - 5),
                        set ? RGB(0xFFFFFF) : RGB(0x4A5262));
                    if (hh & H_CLICK) open_filter(c, e);
                }
        if (E.on && E.sh == b->cur && !same_area(g, act)) {
            struct rect s = AT(g);
            fill(u->c, s, alpha(T.accent, 0.08f));
            outline_of(u->c, s, 1, alpha(T.accent, 0.6f), false, 0);
        }
        if (!E.on && picked_chart < 0) {
            struct rect s = AT(g), a = AT(act);
            color tint = alpha(T.accent, 0.13f);
            if (!same_area(g, act)) {
                fill(u->c, R(s.x, s.y, s.w, a.y - s.y), tint);
                fill(u->c, R(s.x, a.y + a.h, s.w, s.y + s.h - a.y - a.h), tint);
                fill(u->c, R(s.x, a.y, a.x - s.x, a.h), tint);
                fill(u->c, R(a.x + a.w, a.y, s.x + s.w - a.x - a.w, a.h), tint);
            }
            outline_of(u->c, s, 2, T.accent, false, 0);
            if (D.k == DR_FILL && D.moved) outline_of(u->c, AT(fill_goal(g)), 1.5f, T.accent, true, 0);
            if (D.k == DR_CARRY && D.moved) {
                struct area m = g;
                int dr = MAX(-g.r0, D.tr - D.r), dc = MAX(-g.c0, D.tc - D.c);
                m.r0 += dr;
                m.r1 += dr;
                m.c0 += dc;
                m.c1 += dc;
                outline_of(u->c, AT(m), 2, T.accent, true, 0);
            }
            if (!bigsel) {
                struct rect n = R(s.x + s.w - 3.5f, s.y + s.h - 3.5f, 7, 7);
                fill(u->c, inset(n, -1), RGB(0xFFFFFF));
                fill(u->c, n, T.accent);
            }
        }
        for (int i = 0; i < q.n; i++)
            if (q.r[i].sh == b->cur) {
                struct rect a = AT(q.r[i].g);
                fill(u->c, a, alpha(q.r[i].col, 0.12f));
                outline_of(u->c, a, 1.5f, q.r[i].col, E.point && q.r[i].a == E.pa, t);
            }
        if (K.w && K.sh == b->cur && K.id <= b->id && !E.on) {
            outline_of(u->c, AT(K.g), 1.5f, T.accent, true, headless ? 0 : t);
        }
        if (((K.w && K.sh == b->cur) || (E.on && E.point)) && u->state & 1) ui_wake(u, 0.08);
        draw_charts(u, k, ox, oy, !D.k);
        u->c->clip = o;
        if (E.on && !*E.t) {}
    }
    if (FY) fill(u->c, R(r.x, r.y + FY - 1, r.w, 1.5f / u->c->s), RGB(0x9AA3B5));
    if (FX) fill(u->c, R(r.x + FX - 1, r.y, 1.5f / u->c->s, r.h), RGB(0x9AA3B5));
    bar_of(u, vb, &want_y, H, th, false, "down");
    bar_of(u, hb, &want_x, V, tw, true, "across");
    if (E.on) editor(u);
    draw_tip(u);
    int m = menu(u, "cells", CELL_MENU);
    if (m >= 0 && CELL_X[m]) do_it(u, CELL_X[m]);
    m = menu(u, "rows", ROW_MENU);
    if (m >= 0 && ROW_X[m]) do_it(u, ROW_X[m]);
    m = menu(u, "cols", COL_MENU);
    if (m >= 0 && COL_X[m]) do_it(u, COL_X[m]);
    m = menu(u, "chart", "arrow-up:To the front|copy:Duplicate|-|trash:Delete the chart");
    if (m >= 0 && picked_chart >= 0 && picked_chart < W->nch) {
        int i = picked_chart;
        if (m == 3) drop_chart(i);
        else {
            begin(NULL);
            w = own_ws(b, b->cur);
            struct chart *k = w->ch[i];
            if (m == 0) {
                memmove(w->ch + i, w->ch + i + 1, (w->nch - i - 1) * sizeof(*w->ch));
                w->ch[w->nch - 1] = k;
            } else {
                struct chart *n = chart_copy(k);
                n->x += 24;
                n->y += 24;
                w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
                w->ch[w->nch++] = n;
            }
            picked_chart = w->nch - 1;
        }
        u->again = true;
    }
}

// ---- below the table: the names of the tables, sums, zoom ---------------------------------------
static const char *sums(void) {  // what the selected cells add up to
    static char t[200];
    static u32 gen, id;
    static struct area of;
    static int sh = -1;
    struct area g = sel();
    if (gen == b->gen && id == b->id && sh == b->cur && same_area(of, g)) return t;
    gen = b->gen;
    id = b->id;
    sh = b->cur;
    of = g;
    *t = 0;
    struct area u = area_clip(W, g);
    double s = 0;
    long n = 0, all = 0;
    const struct ws *w = W;
    for (int r = u.r0; r <= u.r1; r++) {
        const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
        if (!q || q->filtered || q->hidden) continue;
        for (int i = 0; i < q->n; i++) {
            const struct wcell *k = &q->c[i];
            if (k->col < u.c0 || k->col > u.c1 || k->t == V_NONE) continue;
            struct val v = k->t == V_FORM ? bk_val(b, sh, r, k->col) : (struct val){ .t = k->t };
            if (k->t == V_NUM) v.n = k->n;
            if (v.t != V_NONE) all++;
            if (v.t == V_NUM) {
                s += v.n;
                n++;
            }
        }
    }
    if (all < 2) return t;
    if (!n) {
        snprintf(t, sizeof(t), "%ld filled", all);
        return t;
    }
    char a[64], c[64];
    const char *f = b->fmt[b->xf[xf_at(w, w->cr, w->cc)].fmt];
    struct val v = { .t = V_NUM };
    v.n = s;
    bool gn = !strcasecmp(f, "General") || fmt_date(f) || !strcmp(f, "@");
    if (gn) {
        fmt_general(a, sizeof(a), s, 10);
        fmt_general(c, sizeof(c), s / n, 8);
    } else {
        fmt_val(a, sizeof(a), &v, f, NULL);
        v.n = s / n;
        fmt_val(c, sizeof(c), &v, f, NULL);
    }
    snprintf(t, sizeof(t), "Sum %s     Average %s     Count %ld", a, c, all);
    return t;
}

static const char *trouble(void) {
    struct val v = bk_val(b, b->cur, W->cr, W->cc);
    if (v.t != V_ERR) return NULL;
    static const char *const M[] = { "", "#NULL!: these ranges have nothing in common", "#DIV/0!: a division by zero",
        "#VALUE!: a text stands where a number is needed", "#REF!: a cell that this formula needs has been deleted",
        "#NAME?: there is no function or range with this name", "#NUM!: no result, or one that is too large",
        "#N/A: nothing was found", "#CIRC!: this formula depends on itself" };
    return M[CLAMP((int)v.n, 0, E_CIRC)];
}

static void bottom(struct ui *u, struct rect t) {
    fill(u->c, t, T.side);
    fill(u->c, R(t.x, t.y, t.w, 1), T.line);
    struct ws *w = W;
    struct rect z = cut_right(&t, MIN(206, t.w * 0.3f));
    if (z.w > 200) {
        if (icon_button(u, center(cut_left(&z, 24), 22, 22), "minus", "Smaller (Ctrl+−)", 0)) do_it(u, X_ZOUT);
        float v = w->zoom;
        if (slider(u, center(cut_left(&z, 104), 96, 18), &v, 0.4f, 2.5f)) set_zoom(v);
        if (icon_button(u, center(cut_left(&z, 24), 22, 22), "plus", "Larger (Ctrl++)", 0)) do_it(u, X_ZIN);
    }
    if (button(u, center(z, 48, 22), sfmt("%.0f%%", w->zoom * 100), B_GHOST | B_SMALL)) do_it(u, X_Z100);
    w = W;
    const char *s = trouble();
    bool bad = s != NULL;
    if (!s) s = sums();
    float sw = MIN(text_w(F_REG, T.fs - 1.5f, s) + 20, t.w * 0.62f);
    if (*s) text_in(u->c, inset2(cut_right(&t, sw), 10, 0), A_RIGHT, F_REG, T.fs - 1.5f, s, bad ? T.bad : T.dim);
    if (icon_button(u, center(cut_left(&t, 32), 25, 25), "plus", "New table", 0)) {
        if (commit()) do_it(u, X_TAB_NEW);
    }
    static float sx;
    struct box o = clip_to(u->c, t);
    bool in = inside(t, u->mx, u->my);
    if (in && u->wheel) {
        sx += u->wheel * 40;
        u->wheel = 0;
    }
    float x = t.x - sx, total = 0;
    static int held = -1;
    static float hx;
    for (int i = 0; i < b->ns; i++)
        if (!b->s[i]->hidden) total += MAX(58, text_w(F_BOLD, T.fs - 0.5f, b->s[i]->name) + 28);
    sx = clampf(sx, 0, MAX(0, total - t.w));
    for (int i = 0; i < b->ns; i++) {
        struct ws *k = b->s[i];
        if (k->hidden) continue;
        float tw = MAX(58, text_w(F_BOLD, T.fs - 0.5f, k->name) + 28);
        struct rect r = R(x, t.y + 1, tw, t.h - 1);
        x += tw;
        bool on = i == b->cur;
        int h = in ? ui_hit(u, ui_id(u, "tab", i, 0), r) : 0;
        if (on) {
            fill(u->c, r, T.dark ? T.bg : RGB(0xFFFFFF));
            fill(u->c, R(r.x, t.y, tw, 2), k->tab ? k->tab : T.accent);
        } else if (h & H_HOVER) fill(u->c, r, T.hover);
        if (k->tab && !on) fill(u->c, R(r.x + 8, r.y + r.h - 4, tw - 16, 2.5f), k->tab);
        fill(u->c, R(r.x + tw - 1, r.y + 6, 1, r.h - 12), T.line);
        text_in(u->c, inset2(r, 6, 0), A_CENTER, on ? F_BOLD : F_REG, T.fs - 0.5f, k->name, on ? T.text : T.dim);
        if (h & H_PRESS) {
            O->take_focus = true;
            if (i != b->cur && ((E.on && ref_spot()) || commit())) {
                b->cur = i;
                picked_chart = -1;
                if (side == SIDE_CHART) side = SIDE_NONE;
                u->again = true;
            }
            held = i;
            hx = u->mx;
        }
        if (h & H_DBL && !E.on) ask(X_TAB_NEW, k->name, i);
        if (h & H_HOVER && u->rpressed && commit()) {
            b->cur = i;
            ask_tab = i;
            menu_open(u, "tab");
            u->again = true;
        }
        if (held >= 0 && held != i && u->down && !E.on && in && fabsf(u->mx - hx) > 12 &&
            u->mx > r.x + (held < i ? tw * 0.5f : 0) && u->mx < r.x + (held < i ? tw : tw * 0.5f)) {
            begin(&held);
            ws_move(b, held, i);
            b->cur = i;
            held = i;
            hx = u->mx;
            u->again = true;
            break;
        }
    }
    if (!u->down) held = -1;
    u->c->clip = o;
    int hid = 0;
    for (int i = 0; i < b->ns; i++) hid += b->s[i]->hidden;
    static char it[300];
    snprintf(it, sizeof(it),
        "edit:Rename…|copy:Duplicate|palette:Colour…|-|chevron-left:%sMove left|chevron-right:%sMove right|-|eye-off:%sHide|eye:%sShow the hidden tables|-|trash:%sDelete",
        ask_tab > 0 ? "" : "!", ask_tab < b->ns - 1 ? "" : "!", b->ns - hid > 1 ? "" : "!", hid ? "" : "!",
        b->ns - hid > 1 ? "" : "!");
    int m = menu(u, "tab", it), i = ask_tab;
    if (m >= 0 && i < b->ns) {
        u->again = true;
        O->take_focus = true;
        if (m == 0) ask(X_TAB_NEW, b->s[i]->name, i);
        else if (m == 2) menu_open(u, "tabcolor");
        else {
            begin(NULL);
            if (m == 1) {
                ws_copy(b, i);
                b->cur = i + 1;
            } else if (m == 4 || m == 5) {
                int to = i + (m == 4 ? -1 : 1);
                ws_move(b, i, to);
                b->cur = to;
            } else if (m == 7) {
                own_ws(b, i)->hidden = true;
                int s = i;
                do s = (s + 1) % b->ns;
                while (b->s[s]->hidden);
                b->cur = s;
            } else if (m == 8) {
                for (int j = 0; j < b->ns; j++)
                    if (b->s[j]->hidden) own_ws(b, j)->hidden = false;
            } else if (m == 10) {
                ws_drop(b, i);
                b->cur = CLAMP(b->cur, 0, b->ns - 1);
                while (b->s[b->cur]->hidden) b->cur = (b->cur + 1) % b->ns;
                say("Deleted. Ctrl+Z brings it back.", false);
            }
        }
    }
    m = menu(u, "tabcolor", "No colour|Blue|Orange|Green|Yellow|Pink|Purple|Red");
    if (m >= 0 && i < b->ns) {
        static const u8 C[] = { 0, 0, 1, 2, 3, 4, 6, 7 };
        begin(NULL);
        own_ws(b, i)->tab = m ? chart_colors[0][C[m]] : 0;
        u->again = true;
    }
}

// ---- beside the table: the chart, colours by value ----------------------------------------------
static bool side_head(struct ui *u, struct rect *r, const char *title) {
    fill(u->c, *r, T.side);
    fill(u->c, R(r->x, r->y, 1, r->h), T.line);
    *r = inset2(*r, 14, 8);
    struct rect h = cut_top(r, 30);
    text_in(u->c, h, A_LEFT, F_BOLD, T.fs + 1, title, T.text);
    bool c = icon_button(u, R(h.x + h.w - 26, h.y + 2, 26, 26), "close", "Close", 0);
    cut_top(r, 6);
    return c;
}

static void side_chart(struct ui *u, struct rect r) {
    struct ws *w = W;
    if (picked_chart < 0 || picked_chart >= w->nch) {
        side = SIDE_NONE;
        u->again = true;
        return;
    }
    struct chart *k = w->ch[picked_chart], n = *k;
    bool ch = false;
    if (side_head(u, &r, "Chart")) {
        picked_chart = -1;
        side = SIDE_NONE;
        O->take_focus = true;
        u->again = true;
        return;
    }
    static struct scroll sc;
    struct rect view = r, c = scroll_begin(u, r, &sc);
    float y0 = c.y;
    c.w -= 6;
    const char *key = "chart";
    static char kt, kd, kx, ky;
    static const struct {
        const char *i, *n;
    } K_[] = { { "chart", "Columns" }, { "chart-bar", "Bars" }, { "chart-line", "Lines" }, { "chart-area", "Areas" },
        { "chart-pie", "Pie" }, { "chart-donut", "Ring" }, { "chart-points", "Points" } };
    float cw = c.w / 4;
    for (int i = 0; i < NCHART; i++) {
        struct rect q = inset(R(c.x + i % 4 * cw, c.y + i / 4 * 56, cw, 56), 3);
        int h = ui_hit(u, ui_id(u, "kind", i, 0), q);
        bool on = n.kind == i;
        round_fill(u->c, q, 7, on ? alpha(T.accent, 0.2f) : h & H_HOVER ? T.hover : T.field);
        if (on) round_line(u->c, q, 7, 1.5f, T.accent);
        icon(u->c, K_[i].i, R(q.x + (q.w - 20) / 2, q.y + 7, 20, 20), on ? T.accent : T.dim);
        text_in(u->c, R(q.x, q.y + 29, q.w, 18), A_CENTER, F_REG, T.fs - 2, K_[i].n, T.text);
        if (h & H_CLICK) {
            n.kind = i;
            ch = true;
        }
    }
    cut_top(&c, 118);
#define NAMED(s) text_in(u->c, cut_top(&c, 20), A_LEFT, F_REG, T.fs - 1, s, T.dim)
    NAMED("Title");
    static char title[120], xt[80], yt[80], data[120];
    static bool typing;
    static u32 of;
    if (of != b->id) typing = false;
    of = b->id;
    snprintf(title, sizeof(title), "%s", n.title);
    if (textbox(u, cut_top(&c, 32), title, sizeof(title), "None", 0) == 1) {
        snprintf(n.title, sizeof(n.title), "%s", title);
        ch = true;
        key = &kt;
    }
    cut_top(&c, 8);
    NAMED("Cells");
    struct str o = { 0 };
    chart_where(b, &n, b->cur, &o);
    if (!typing) snprintf(data, sizeof(data), "%s", o.b);
    struct rect dr = cut_top(&c, 32);
    if (textbox(u, dr, data, sizeof(data), "A1:C10", 0) == 1) {
        typing = true;
        char z[120];
        snprintf(z, sizeof(z), "%s", data);
        char *x = strrchr(z, '!'), *p = z;
        int sh = b->cur;
        if (x) {
            *x = 0;
            if (*p == '\'') {
                p++;
                char *q = strrchr(p, '\'');
                if (q) *q = 0;
            }
            sh = ws_find(b, p, -1);
            p = x + 1;
        }
        struct area g;
        if (sh >= 0 && area_parse(p, &g)) {
            if (!n.set && n.sh == sh && same_area(g, n.data)) goto same;
            n.data = g;
            n.sh = sh;
            n.set = NULL;
            ch = true;
            key = &kd;
        } else {  // "A1:A9, D1:D9": columns that lie apart
            struct chart m = n;
            m.set = NULL;
            if (chart_areas(b, &m, b->cur, data)) {
                n = m;
                ch = true;
                key = &kd;
            }
        }
    same:;
    }
    free(o.b);
    if (typing) {
        struct area g;
        char *p = strrchr(data, '!');
        struct chart m = { .kind = n.kind };
        bool ok = area_parse(p ? p + 1 : data, &g) || chart_areas(b, &m, b->cur, data);
        cset_drop(m.set);
        if (!ok) round_line(u->c, dr, T.rad_s, 1.5f, T.bad);
    }
    cut_top(&c, 8);
    int v;
    bool rounds = n.kind == CH_PIE || n.kind == CH_DONUT;
#define CHECK(field, text)                            \
    do {                                              \
        v = n.field;                                  \
        if (checkbox(u, cut_top(&c, 28), text, &v)) { \
            n.field = v;                              \
            ch = true;                                \
        }                                             \
    } while (0)
    if (!n.set) {
        CHECK(head_row, "The first row has names");
        CHECK(head_col, "The first column has names");
        CHECK(by_row, "Every row is a series");
    }
    if (n.kind <= CH_BAR || n.kind == CH_AREA) { CHECK(stacked, "On top of each other"); }
    if (n.kind == CH_LINE) { CHECK(smooth, "Round lines"); }
    CHECK(legend, "Names of the colours");
    CHECK(labels, rounds ? "Shares" : "Values");
    if (!rounds) {
        cut_top(&c, 6);
        NAMED("Below the chart");
        snprintf(xt, sizeof(xt), "%s", n.xt);
        if (textbox(u, cut_top(&c, 32), xt, sizeof(xt), "None", 0) == 1) {
            snprintf(n.xt, sizeof(n.xt), "%s", xt);
            ch = true;
            key = &kx;
        }
        cut_top(&c, 8);
        NAMED("Beside the chart");
        snprintf(yt, sizeof(yt), "%s", n.yt);
        if (textbox(u, cut_top(&c, 32), yt, sizeof(yt), "None", 0) == 1) {
            snprintf(n.yt, sizeof(n.yt), "%s", yt);
            ch = true;
            key = &ky;
        }
    }
    cut_top(&c, 8);
    NAMED("Colours");
    for (int i = 0; i < NPALETTE; i++) {
        struct rect q = cut_top(&c, 28);
        int h = ui_hit(u, ui_id(u, "palette", i, 0), q);
        bool on = n.palette == i && !n.own[0];
        if (on || h & H_HOVER) round_fill(u->c, q, 6, on ? alpha(T.accent, 0.2f) : T.hover);
        float s = (q.w - 16) / 8;
        for (int j = 0; j < 8; j++) round_fill(u->c, R(q.x + 8 + j * s, q.y + 7, s - 2, 14), 3, chart_colors[i][j]);
        if (h & H_CLICK) {
            n.palette = i;
            n.own[0] = 0;
            ch = true;
        }
    }
    cut_top(&c, 12);
    if (button(u, cut_top(&c, 32), "trash|Delete", 0)) {
        drop_chart(picked_chart);
        scroll_end(u, view, &sc, c.y - y0 + 12);
        u->again = true;
        return;
    }
    scroll_end(u, view, &sc, c.y - y0 + 12);
    if (ch) {
        if (!strcmp(key, "chart")) begin(NULL);
        else begin(key);
        of = b->id;
        k = own_chart(picked_chart);
        int ref = k->ref;
        if (k->set != n.set) cset_drop(k->set);
        *k = n;
        k->ref = ref;
        u->again = true;
    }
}

static const struct {
    const char *n;
    color bg, ink;
} SHADES[] = { { "Green", RGB(0xCDF2DB), RGB(0x0B6B3A) }, { "Yellow", RGB(0xFFF0B8), RGB(0x7A5200) },
    { "Red", RGB(0xFFD9D6), RGB(0xA3231C) }, { "Blue", RGB(0xD6E8FD), RGB(0x174EA6) } };

static void side_rules(struct ui *u, struct rect r) {
    if (side_head(u, &r, "Colours by value")) {
        side = SIDE_NONE;
        O->take_focus = true;
        u->again = true;
        return;
    }
    static struct scroll sc;
    struct rect view = r, c = scroll_begin(u, r, &sc);
    float y0 = c.y;
    c.w -= 6;
    static int kind, shade;
    static char a[60], z[40];
    struct area g = area_clip(W, sel());
    if (g.r1 < g.r0 || !many()) g = whole_c(sel()) ? sel() : work_area();
    NAMED("Colour these cells when the value is");
    static const char *const KN[] = { "Larger than", "Smaller than", "Between", "Equal to", "A text with",
        "There twice", "Among the highest", "Colour scale", "Bars" };
    dropdown(u, cut_top(&c, 32),
        "Larger than|Smaller than|Between|Equal to|A text with|There twice|Among the highest|Colour scale|Bars", &kind);
    cut_top(&c, 8);
    if (kind != CF_DOUBLE && kind < CF_SCALE) {
        struct rect l = cut_top(&c, 32);
        if (kind == CF_BETWEEN) {
            textbox(u, cut_left(&l, (l.w - 30) / 2), a, sizeof(a), "0", 0);
            text_in(u->c, cut_left(&l, 30), A_CENTER, F_REG, T.fs, "to", T.dim);
            textbox(u, l, z, sizeof(z), "100", 0);
        } else textbox(u, l, a, sizeof(a), kind == CF_TEXT ? "Text" : kind == CF_TOP ? "10" : "Value", 0);
        cut_top(&c, 8);
    }
    struct rect l = cut_top(&c, 30);
    for (int i = 0; i < 4; i++) {
        struct rect q = inset(cut_left(&l, 38), 2);
        int h = ui_hit(u, ui_id(u, "shade", i, 0), q);
        round_fill(u->c, q, 6, SHADES[i].bg);
        text_in(u->c, q, A_CENTER, F_BOLD, T.fs, "12", SHADES[i].ink);
        if (shade == i) round_line(u->c, inset(q, -1), 7, 2, T.accent);
        if (h & H_CLICK) shade = i;
        tooltip(u, q, SHADES[i].n);
    }
    cut_top(&c, 8);
    if (button(u, cut_top(&c, 34), sfmt("plus|For %s", area_name(g)), B_PRIMARY)) {
        struct cond q = { .g = g, .kind = kind, .col = SHADES[shade].ink, .bg = SHADES[shade].bg };
        bool ok = true;
        double d;
        if (kind <= CF_BETWEEN) ok = num_parse(a, &q.a, NULL) && (kind != CF_BETWEEN || num_parse(z, &q.b, NULL));
        else if (kind == CF_EQUAL) {
            if (num_parse(a, &d, NULL)) q.a = d;
            else {
                snprintf(q.text, sizeof(q.text), "%s", a);
                ok = *a;
            }
        } else if (kind == CF_TEXT) {
            snprintf(q.text, sizeof(q.text), "%s", a);
            ok = *a;
        } else if (kind == CF_TOP) {
            q.a = *a && num_parse(a, &d, NULL) ? CLAMP(d, 1, 1000) : 10;
        } else if (kind == CF_SCALE) {
            q.col = RGB(0xFFFFFF);
            q.bg = mix(SHADES[shade].bg, SHADES[shade].ink, 0.35f);
        } else if (kind == CF_BARS) {
            q.col = 0;
            q.bg = mix(SHADES[shade].bg, SHADES[shade].ink, 0.45f);
        }
        if (!ok)
            say(kind == CF_TEXT || kind == CF_EQUAL ? "Type what the cells have to contain" : "Type a number first",
                true);
        else {
            begin(NULL);
            struct ws *w = own_ws(b, b->cur);
            w->cf = realloc(w->cf, (w->ncf + 1) * sizeof(*w->cf));
            w->cf[w->ncf++] = q;
            bk_touch(b);
            u->again = true;
        }
    }
    cut_top(&c, 14);
    struct ws *w = W;
    if (w->ncf) NAMED("Rules of this table");
    for (int i = 0; i < w->ncf; i++) {
        const struct cond *q = &w->cf[i];
        struct rect k = cut_top(&c, 44);
        round_fill(u->c, inset2(k, 0, 2), 6, T.field);
        if (list_row(u, inset2(k, 0, 2), q, false) & H_PRESS) {
            struct area v = q->g;
            pick_area(v);
            reveal = true;
            u->again = true;
        }
        round_fill(u->c, R(k.x + 8, k.y + 12, 20, 20), 5, q->bg ? q->bg : RGB(0xFFFFFF));
        char t[90];
        snprintf(t, sizeof(t), "%s %s", KN[MIN(q->kind, NCF - 1)],
            q->kind == CF_BETWEEN ? sfmt("%s and %s", num_str(q->a), sfmt("%s", num_str(q->b)))
                : *q->text        ? q->text
                : q->kind == CF_DOUBLE || q->kind >= CF_SCALE ? ""
                                                              : num_str(q->a));
        text_in(u->c, R(k.x + 36, k.y + 6, k.w - 66, 17), A_LEFT, F_MED, T.fs - 0.5f, t, T.text);
        text_in(u->c, R(k.x + 36, k.y + 22, k.w - 66, 15), A_LEFT, F_REG, T.fs - 2, area_name(q->g), T.dim);
        if (icon_button(u, R(k.x + k.w - 30, k.y + 9, 26, 26), "trash", "Remove", 0)) {
            begin(NULL);
            w = own_ws(b, b->cur);
            memmove(w->cf + i, w->cf + i + 1, (--w->ncf - i) * sizeof(*w->cf));
            bk_touch(b);
            u->again = true;
            break;
        }
    }
    scroll_end(u, view, &sc, c.y - y0 + 10);
}

// ---- dialogs ------------------------------------------------------------------------------------
static int by_text(const void *x, const void *y) {
    const char *a = *(char *const *)x, *c = *(char *const *)y;
    double p, q;
    bool n = num_parse(a, &p, NULL), m = num_parse(c, &q, NULL);
    if (n && m) return p < q ? -1 : p > q;
    if (n != m) return n ? -1 : 1;
    return cmp_text(a, c);
}

static void open_filter(int col, struct rect at) {
    for (int i = 0; i < FI.n; i++) free(FI.v[i]);
    free(FI.v);
    free(FI.on);
    free(FI.cnt);
    memset(&FI, 0, sizeof(FI));
    struct ws *w = W;
    struct area g = area_clip(w, w->filter);
    FI.open = true;
    FI.col = col;
    FI.at = at;
    const struct filt *f = NULL;
    for (int i = 0; i < w->nflt; i++)
        if (w->flt[i].col == col) f = &w->flt[i];
    char t[600];
    int cap = 0;
    char **all = NULL;
    int n = 0;
    for (int r = g.r0 + 1; r <= g.r1; r++) {
        bool other = false;
        for (int i = 0; i < w->nflt && !other; i++)
            if (w->flt[i].col != col) {
                struct val v;
                cell_text(b, b->cur, r, w->flt[i].col, t, sizeof(t), NULL, &v);
                for (char *q = t; *q; q++)
                    if (*q == '\n') *q = ' ';
                other = filter_hides(&w->flt[i], t);
            }
        if (other) continue;
        struct val v;
        cell_text(b, b->cur, r, col, t, sizeof(t), NULL, &v);
        for (char *q = t; *q; q++)
            if (*q == '\n') *q = ' ';
        if (!*t) {
            FI.nblank++;
            continue;
        }
        if (n == cap) all = realloc(all, (cap = cap * 2 + 64) * sizeof(char *));
        all[n++] = strdup(t);
    }
    if (n) qsort(all, n, sizeof(char *), by_text);
    FI.v = malloc((n + 1) * sizeof(char *));
    FI.on = malloc(n + 1);
    FI.cnt = calloc(n + 1, sizeof(int));
    for (int i = 0; i < n; i++) {
        if (FI.n && !strcmp(FI.v[FI.n - 1], all[i])) {
            FI.cnt[FI.n - 1]++;
            free(all[i]);
            continue;
        }
        FI.v[FI.n] = all[i];
        FI.cnt[FI.n] = 1;
        FI.on[FI.n++] = !(f && filter_hides(f, all[i]));
    }
    free(all);
    FI.blank = !(f && f->blank);
}

static void filter_box(struct ui *u) {
    struct rect q = popover(u, FI.at, 270, 396, &FI.open), l = cut_top(&q, 30);
    if (button(u, cut_left(&l, l.w / 2 - 3), "Upwards", B_SMALL)) {
        FI.open = false;
        W->cr = W->ar = W->filter.r0;
        W->cc = W->ac = FI.col;
        sort_quick(false);
    }
    cut_left(&l, 6);
    if (button(u, l, "Downwards", B_SMALL)) {
        FI.open = false;
        W->cr = W->ar = W->filter.r0;
        W->cc = W->ac = FI.col;
        sort_quick(true);
    }
    cut_top(&q, 8);
    textbox(u, cut_top(&q, 32), FI.q, sizeof(FI.q), "Search", E_FOCUS);
    cut_top(&q, 6);
    struct rect bt = cut_bottom(&q, 34);
    cut_bottom(&q, 8);
    int shown = 0, on = 0;
    for (int i = 0; i < FI.n; i++)
        if (!*FI.q || has_text(FI.v[i], FI.q)) {
            shown++;
            on += FI.on[i];
        }
    bool bl = FI.nblank && !*FI.q;
    if (bl) {
        shown++;
        on += FI.blank;
    }
    int all = on == shown && shown;
    if (checkbox(u, cut_top(&q, 28), *FI.q ? "All that match" : "All", &all)) {
        for (int i = 0; i < FI.n; i++)
            if (!*FI.q || has_text(FI.v[i], FI.q)) FI.on[i] = all;
        if (bl) FI.blank = all;
    }
    struct rect view = q, c = scroll_begin(u, q, &FI.sc);
    float y = c.y;
    for (int i = 0; i <= FI.n; i++) {
        if (i == FI.n ? !bl : *FI.q && !has_text(FI.v[i], FI.q)) continue;
        struct rect k = R(c.x, y, c.w - 14, 26);
        y += 26;
        if (k.y > view.y + view.h || k.y + k.h < view.y) continue;
        int v = i == FI.n ? FI.blank : FI.on[i];
        struct rect n = cut_right(&k, 40);
        if (checkbox(u, k, i == FI.n ? "(empty)" : FI.v[i], &v)) {
            if (i == FI.n) FI.blank = v;
            else FI.on[i] = v;
        }
        text_in(u->c, n, A_RIGHT, F_REG, T.fs - 1.5f, sfmt("%d", i == FI.n ? FI.nblank : FI.cnt[i]), T.faint);
    }
    scroll_end(u, view, &FI.sc, y - c.y);
    bool any = FI.blank && FI.nblank;
    for (int i = 0; i < FI.n; i++) any |= FI.on[i] && (!*FI.q || has_text(FI.v[i], FI.q));
    bool ok = button(u, cut_right(&bt, 84), "Apply", any ? B_PRIMARY : B_PRIMARY | B_OFF) || (any && ui_accept(u));
    cut_right(&bt, 8);
    if (button(u, cut_right(&bt, 84), "Cancel", 0)) FI.open = false;
    popover_end(u);
    if (ok && any) {
        FI.open = false;
        O->take_focus = true;
        begin(NULL);
        struct ws *w = own_ws(b, b->cur);
        int k = 0;
        for (int i = 0; i < w->nflt; i++)
            if (w->flt[i].col == FI.col) free(w->flt[i].hide);
            else w->flt[k++] = w->flt[i];
        w->nflt = k;
        struct str h = { 0 };
        bool hide = false;
        for (int i = 0; i < FI.n; i++)
            if (!FI.on[i] || (*FI.q && !has_text(FI.v[i], FI.q))) {
                put(&h, FI.v[i], -1);
                put(&h, "\n", 1);
                hide = true;
            }
        bool blank = !FI.blank || (*FI.q && FI.nblank);
        if (hide || (blank && FI.nblank)) {
            w->flt = realloc(w->flt, (w->nflt + 1) * sizeof(*w->flt));
            w->flt[w->nflt++] = (struct filt){ .col = FI.col, .blank = blank, .hide = h.b ? h.b : strdup("") };
        } else free(h.b);
        filter_run(b, b->cur);
        pos_dirty();
        u->again = true;
    }
    if (!FI.open) {
        O->take_focus = true;
        u->again = true;
    }
}

static void sort_box(struct ui *u) {
    struct rect q = modal(u, 460, 154 + SO.n * 42 + (SO.n < 3 ? 38 : 0), "Sort");
    int hd = SO.head;
    checkbox(u, cut_top(&q, 28), sfmt("%s has names in the first row", area_name(SO.g)), &hd);
    SO.head = hd;
    cut_top(&q, 8);
    static char it[6000];
    int n = 0;
    for (int c = SO.g.c0; c <= MIN(SO.g.c1, SO.g.c0 + 99); c++) {
        char t[60], nm[8];
        struct val v = { 0 };
        *t = 0;
        col_name(nm, c);
        if (SO.head) cell_text(b, b->cur, SO.g.r0, c, t, sizeof(t), NULL, &v);
        for (char *p = t; *p; p++)
            if (strchr("|:\n\t", *p)) *p = ' ';
        n += snprintf(it + n, sizeof(it) - n, "%s%s", c > SO.g.c0 ? "|" : "", *t ? t : sfmt("Column %s", nm));
    }
    for (int i = 0; i < SO.n; i++) {
        struct rect l = cut_top(&q, 32);
        cut_top(&q, 10);
        text_in(u->c, cut_left(&l, 58), A_LEFT, F_REG, T.fs, i ? "then by" : "Sort by", T.dim);
        dropdown(u, cut_left(&l, l.w - 206), it, &SO.by[i]);
        cut_left(&l, 10);
        segmented(u, l, "Upwards|Downwards", &SO.down[i]);
    }
    if (SO.n < 3 &&
        button(u, cut_left(&(struct rect){ q.x, q.y, 150, 28 }, 150), "plus|One more column", B_GHOST | B_SMALL))
        SO.n++;
    struct rect bt = cut_bottom(&q, 34);
    bool ok = button(u, cut_right(&bt, 90), "Sort", B_PRIMARY) || ui_accept(u);
    cut_right(&bt, 10);
    bool no = button(u, cut_right(&bt, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok) {
        int by[3];
        bool dn[3];
        for (int i = 0; i < 3; i++) {
            by[i] = SO.g.c0 + SO.by[i];
            dn[i] = SO.down[i];
        }
        begin(NULL);
        if (!area_sort(b, b->cur, SO.g, SO.head, by, dn, SO.n))
            say("Cells that are joined cannot be sorted. Split them first.", true);
        if (W->nflt) filter_run(b, b->cur);
    }
    if (ok || no) {
        SO.open = false;
        O->take_focus = true;
        u->again = true;
    }
}

static void func_box(struct ui *u) {
    struct rect q = modal(u, 560, 460, "Functions");
    if (textbox(u, cut_top(&q, 32), DL.q, sizeof(DL.q), "Search: name or what it does", E_FOCUS) == 1) {
        DL.sel = 0;
        DL.sc.to = 0;
    }
    cut_top(&q, 10);
    struct rect bt = cut_bottom(&q, 34);
    cut_bottom(&q, 10);
    struct rect info = cut_bottom(&q, 52);
    cut_bottom(&q, 6);
    static const struct func *hit[400];
    int n = 0;
    const struct func *f;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; (f = func_at(i)) && n < 400; i++) {
            bool first = !strncasecmp(f->name, DL.q, strlen(DL.q));
            if (pass ? !first && (has_text(f->name, DL.q) || has_text(f->about, DL.q)) : first) hit[n++] = f;
        }
    DL.sel = CLAMP(DL.sel, 0, MAX(n - 1, 0));
    if (!u->key_used && u->key == KEY_DOWN && DL.sel < n - 1) DL.sel++;
    if (!u->key_used && u->key == KEY_UP && DL.sel) DL.sel--;
    if (u->key) {
        float y = DL.sel * 28;
        if (y < DL.sc.to) DL.sc.to = y;
        if (y + 28 > DL.sc.to + q.h) DL.sc.to = y + 28 - q.h;
    }
    bool ok = false;
    struct rect view = q, c = scroll_begin(u, q, &DL.sc);
    for (int i = 0; i < n; i++) {
        struct rect k = R(c.x, c.y + i * 28, c.w - 14, 28);
        if (k.y > view.y + view.h || k.y + 28 < view.y) continue;
        int h = list_row(u, k, hit[i], i == DL.sel);
        if (h & H_PRESS) DL.sel = i;
        if (h & H_DBL) ok = true;
        text_in(u->c, R(k.x + 10, k.y, 130, 28), A_LEFT, F_MED, T.fs, hit[i]->name, T.text);
        text_in(u->c, R(k.x + 146, k.y, k.w - 154, 28), A_LEFT, F_REG, T.fs - 1, hit[i]->about, T.dim);
    }
    if (!n) text_in(u->c, view, A_CENTER, F_REG, T.fs, "Nothing found", T.faint);
    scroll_end(u, view, &DL.sc, n * 28);
    if (n) {
        text_in(u->c, cut_top(&info, 24), A_LEFT, F_MED, T.fs, sfmt("%s(%s)", hit[DL.sel]->name, hit[DL.sel]->args),
            T.text);
        text_wrap(u->c, info, A_LEFT, F_REG, T.fs - 1, hit[DL.sel]->about, T.dim);
    }
    ok |= button(u, cut_right(&bt, 90), "Use", n ? B_PRIMARY : B_PRIMARY | B_OFF) || ui_accept(u);
    cut_right(&bt, 10);
    bool no = button(u, cut_right(&bt, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok && n) {
        if (!E.on) ed_start("=", false);
        if (*E.t != '=') {
            E.cur = E.sel = 0;
            ed_put("=", 1);
            E.cur = E.sel = strlen(E.t);
        }
        char t[80];
        snprintf(t, sizeof(t), "%s(", hit[DL.sel]->name);
        ed_put(t, -1);
        if (!*hit[DL.sel]->args) ed_put(")", 1);
        E.quick = true;
    }
    if ((ok && n) || no) {
        DL.open = false;
        if (no && E.on && !strcmp(E.t, "=")) ed_stop();
        O->take_focus = true;
        u->again = true;
    }
}

static void format_box(struct ui *u) {
    static const char *const S[] = { "General", "0", "0.00", "#,##0", "#,##0.00", "#,##0.00;[Red]-#,##0.00", "0%",
        "0.00%", "0.00E+00", "# ?/?", "\"₹\"#,##0.00", "#,##0.00 \"€\"", "\"$\"#,##0.00", "\"£\"#,##0.00", "\"¥\"#,##0",
        "dd/mm/yyyy", "mm/dd/yyyy", "yyyy-mm-dd", "d mmm yyyy", "d mmmm yyyy", "dddd, d mmmm", "mmm yyyy", "h:mm",
        "h:mm AM/PM", "h:mm:ss", "[h]:mm", "dd/mm/yyyy h:mm", "0.0 \"kg\"", "\"No. \"0", "@" };
    struct rect q = modal(u, 520, 468, "How the value is shown"), l = cut_top(&q, 40);
    struct val v = bk_val(b, b->cur, W->cr, W->cc);
    char t[200];
    color ink = T.text;
    if (v.t == V_NONE) {
        v.t = V_NUM;
        v.n = 1234.5678;
    }
    fmt_val(t, sizeof(t), &v, DL.code, &ink);
    round_fill(u->c, l, 8, T.field);
    text_in(u->c, inset2(l, 12, 0), A_CENTER, F_MED, T.fs + 4, t, ink);
    cut_top(&q, 10);
    struct rect bt = cut_bottom(&q, 34);
    cut_bottom(&q, 12);
    l = cut_bottom(&q, 32);
    text_in(u->c, cut_left(&l, 64), A_LEFT, F_REG, T.fs, "Pattern", T.dim);
    bool ok = textbox(u, l, DL.code, sizeof(DL.code), "0.00", E_MONO) == 2;
    cut_bottom(&q, 10);
    struct rect view = q, c = scroll_begin(u, q, &DL.sc);
    for (int i = 0; i < LEN(S); i++) {
        struct rect k = R(c.x, c.y + i * 28, c.w - 14, 28);
        if (k.y > view.y + view.h || k.y + 28 < view.y) continue;
        struct val s = { .t = V_NUM };
        s.n = fmt_date(S[i])                            ? 46380.604166667
            : strchr(S[i], '%')                         ? 0.1234
            : strstr(S[i], "[Red]")                     ? -1234.5
            : strchr(S[i], '/')                         ? 1.5
            : strstr(S[i], "No.") || strstr(S[i], "kg") ? 12
                                                        : 1234.5;
        char e[100];
        color ic = T.text;
        fmt_val(e, sizeof(e), &s, S[i], &ic);
        int h = list_row(u, k, S[i], !strcmp(S[i], DL.code));
        if (h & H_PRESS) snprintf(DL.code, sizeof(DL.code), "%s", S[i]);
        if (h & H_DBL) ok = true;
        text_in(u->c, R(k.x + 10, k.y, k.w / 2, 28), A_LEFT, F_MED, T.fs, *S[i] == '@' ? "Text as typed" : e, ic);
        text_in(u->c, R(k.x + k.w / 2, k.y, k.w / 2 - 10, 28), A_RIGHT, F_MONO, T.fs - 2, S[i], T.faint);
    }
    scroll_end(u, view, &DL.sc, LEN(S) * 28);
    ok |= button(u, cut_right(&bt, 90), "Use", *DL.code ? B_PRIMARY : B_PRIMARY | B_OFF) || ui_accept(u);
    cut_right(&bt, 10);
    bool no = button(u, cut_right(&bt, 90), "Cancel", 0) || ui_key(u, 0, KEY_ESC);
    modal_end(u);
    if (ok && *DL.code) {
        set_fmt(DL.code);
        static const char *const M[] = { "₹", "€", "$", "£", "¥" };
        for (int i = 0; i < 5; i++)
            if (strstr(DL.code, M[i])) {
                money = M[i];
                write_file(config_path("sheets-money"), money, strlen(money));
            }
    }
    if ((ok && *DL.code) || no) {
        DL.open = false;
        O->take_focus = true;
        u->again = true;
    }
}

static void names_box(struct ui *u) {
    static struct scroll sc;
    struct rect q = modal(u, 480, 380, "Names");
    struct rect bt = cut_bottom(&q, 34);
    cut_bottom(&q, 10);
    if (!b->nnm)
        text_wrap(u->c, inset2(q, 20, 60), A_CENTER, F_REG, T.fs,
            "A name stands for a range of cells in formulas, like =SUM(Income). Select cells and type a name into the field at the top left.",
            T.dim);
    struct rect view = q, c = scroll_begin(u, q, &sc);
    for (int i = 0; i < b->nnm; i++) {
        struct rect k = R(c.x, c.y + i * 34, c.w - 14, 34);
        int h = list_row(u, k, b->nm[i].f, false);
        text_in(u->c, R(k.x + 10, k.y, 160, 34), A_LEFT, F_MED, T.fs, b->nm[i].name, T.text);
        text_in(u->c, R(k.x + 180, k.y, k.w - 220, 34), A_LEFT, F_REG, T.fs - 1, b->nm[i].f->src, T.dim);
        if (icon_button(u, R(k.x + k.w - 32, k.y + 4, 26, 26), "trash", "Forget this name", 0)) {
            char n[64];
            snprintf(n, sizeof(n), "%s", b->nm[i].name);
            begin(NULL);
            bk_name(b, n, NULL);
            u->again = true;
            break;
        }
        if (h & H_CLICK) {
            goto_name(b->nm[i].name);
            names_open = false;
        }
    }
    scroll_end(u, view, &sc, b->nnm * 34);
    if (button(u, cut_right(&bt, 90), "Close", B_PRIMARY) || ui_key(u, 0, KEY_ESC) || ui_accept(u)) names_open = false;
    modal_end(u);
    if (!names_open) {
        O->take_focus = true;
        u->again = true;
    }
}

static void dialogs(struct ui *u) {
    if (FI.open) filter_box(u);
    if (SO.open) sort_box(u);
    if (DL.open) {
        if (DL.fmt) format_box(u);
        else func_box(u);
    }
    if (names_open) names_box(u);
    if (!ask_what) return;
    bool tab = ask_what == X_TAB_NEW;
    int r = ask_text(u,
        tab ? "Name of the table"
            : ask_what == X_WIDTH ? "Width in cm"
                                  : "Height in cm",
        tab ? "Name" : "2.5", ask_buf, sizeof(ask_buf), "Use");
    if (!r) return;
    int what = ask_what;
    ask_what = 0;
    O->take_focus = true;
    u->again = true;
    if (r != 1) return;
    if (tab) {
        char n[64];
        snprintf(n, sizeof(n), "%.31s", ask_buf);
        for (int l = strlen(n); l && ((u8)n[l - 1] >= 0xC0);) n[--l] = 0;
        int have = ws_find(b, n, -1);
        if (!*n || strpbrk(n, "[]*?:/\\")) say("A name must not be empty or contain [ ] * ? : / \\", true);
        else if (have >= 0 && have != ask_tab) say(sfmt("There is a table called “%s” already", n), true);
        else if (ask_tab < b->ns && strcmp(b->s[ask_tab]->name, n)) {
            begin(NULL);
            ws_name(b, ask_tab, n);
        }
        return;
    }
    for (char *p = ask_buf; *p; p++)
        if (*p == ',') *p = '.';
    float v = atof(ask_buf) * 28.3465f;
    if (v < 2 || v > 1500) {
        say("Type a number like 2.5", true);
        return;
    }
    struct area g = sel();
    begin(NULL);
    if (what == X_WIDTH)
        for (int c = g.c0; c <= MIN(g.c1, g.c0 + 2000); c++) own_col(c)->w = v;
    else {
        struct ws *w = own_ws(b, b->cur);
        for (int i = g.r0; i <= MIN(g.r1, g.r0 + 20000); i++) own_row(w, i)->h = v;
    }
    pos_dirty();
}

// ---- the window ---------------------------------------------------------------------------------
static void frame(struct ui *u, void *data) {
    (void)data;
    u32 id = b->id, gen = b->gen;
    struct rect t, r = header_bar(u, 42, &t);
    bool busy = of_blocked() || SO.open || DL.open || names_open || ask_what || FI.open;
    int o = of_bar(u, &t, b->at > 0, b->at + 1 < b->nu);
    static const int OB[] = { 0, 0, X_SAVE, X_UNDO, X_REDO, X_PDF };
    if (o == OF_MENU) menu_open(u, "file");
    else if (o) do_it(u, OB[o]);
    static const int FM[] = { X_NEW, X_OPEN, X_HOME, 0, X_SAVE, X_SAVEAS, X_PDF, 0, X_FIND, X_NAMES, X_FUNC, 0, X_RULES,
        X_FREEZE, X_LINES, X_COUNT_AGAIN, 0, X_FULL };
    static char fm[900];
    const struct ws *w = W;
    snprintf(fm, sizeof(fm),
        "file-plus:New spreadsheet\tCtrl+N|folder-open:Open…\tCtrl+O|home:Start page|-|save:Save\tCtrl+S|Save as…\tCtrl+Shift+S|download:Export as PDF…\tCtrl+P|-|search:Find and replace\tCtrl+F|tag:Names…|sigma:Functions…|-|palette:Colours by value…|snow:%s|grid:%sLines between the cells|refresh:Calculate again\tF9|-|fullscreen:Full screen\tF11",
        w->fr || w->fc ? "Stop freezing" : "Freeze up to here", w->nolines ? "" : "*");
    int m = menu(u, "file", O->start ? "file-plus:New spreadsheet\tCtrl+N|folder-open:Open…\tCtrl+O" : fm);
    if (m >= 0 && m < LEN(FM) && FM[m]) do_it(u, FM[m]);
    if (O->start) of_start(u, r);
    else {
        ribbon(u, &r);
        formula_bar(u, cut_top(&r, 31));
        if (finding) {
            int x;
            if (!find_fields(u, &r, find, sizeof(find), repl, sizeof(repl), &cased, matches, &x)) finding = false;
            else {
                if (x) commit();
                if (x == FIND_TYPED || x == FIND_CASE) matches = count_hits(0);
                if (x == FIND_NEXT || x == FIND_PREV) matches = count_hits(x == FIND_NEXT ? 1 : -1);
                if (x == FIND_ONE && matches) {
                    begin(NULL);
                    swap_text(W->cr, W->cc);
                    matches = count_hits(1);
                }
                if (x == FIND_ALL) {
                    begin(NULL);
                    int n = 0;
                    for (int i = 0; i < W->nrow; i++)
                        for (int j = 0; W->row[i] && j < W->row[i]->n; j++)
                            if (W->row[i]->c[j].t != V_NONE) n += swap_text(i, W->row[i]->c[j].col);
                    say(sfmt("%d cells changed", n), false);
                    matches = count_hits(0);
                }
                if (x) u->again = true;
            }
        }
        of_warn(u, &r);
        bottom(u, cut_bottom(&r, 30));
        if (side) {
            struct rect s = cut_right(&r, MIN(272, r.w * 0.5f));
            if (side == SIDE_CHART) side_chart(u, s);
            else side_rules(u, s);
        }
        if (finding && O->take_focus && !E.on && u->layer >= u->top_layer && !u->pressed) O->take_focus = false;
        table(u, r);
        of_keep(u);
    }
    if (u->key && !u->key_used && !u->pop.id && !busy) {
        static const struct {
            int m, k, x;
        } K_[] = { { M_CTRL, 'N', X_NEW }, { M_CTRL, 'O', X_OPEN }, { M_CTRL, 'S', X_SAVE },
            { M_CTRL | M_SHIFT, 'S', X_SAVEAS }, { M_CTRL, 'P', X_PDF }, { M_CTRL, 'F', X_FIND },
            { M_CTRL, 'H', X_FIND }, { 0, KEY_F11, X_FULL }, { M_CTRL, '+', X_ZIN }, { M_CTRL, '=', X_ZIN },
            { M_CTRL | M_SHIFT, '+', X_ZIN }, { M_CTRL, '-', X_ZOUT }, { M_CTRL, '0', X_Z100 } };
        for (int i = 0; i < LEN(K_); i++)
            if (ui_key(u, K_[i].m, K_[i].k)) {
                do_it(u, K_[i].x);
                break;
            }
        if (!O->start && *find && (ui_key(u, 0, KEY_F3) || ui_key(u, M_SHIFT, KEY_F3))) {
            matches = count_hits(u->mods & M_SHIFT ? -1 : 1);
            u->again = true;
        }
    }
    if (b->id != id || b->gen != gen) {
        O->changed_at = u->t;
        ui_wake(u, 0.5);
    }
    color_frame(u);
    dialogs(u);
    of_end(u);
}

const struct office *office_sheets(void) { return &of; }

int app_sheets(int c, char **v) {
    prefs_load();
    month_first = P.date_fmt == 1;
    static char keep[8];
    tzset();
    static const struct {
        const char *z, *m;
    } Z_[] = { { "IST", "₹" }, { "CET", "€" }, { "EET", "€" }, { "WET", "€" }, { "GMT", "£" }, { "JST", "¥" } };
    for (int i = 0; i < LEN(Z_); i++)
        if (!strcmp(tzname[0], Z_[i].z)) money = Z_[i].m;
    char *t = read_file(config_path("sheets-money"), NULL);
    if (t && *t && strlen(t) < sizeof(keep)) {
        strcpy(keep, t);
        money = keep;
    }
    free(t);
    b = bk_new();
    bk_ready(b);
    return of_main(&of, c, v, frame);
}
