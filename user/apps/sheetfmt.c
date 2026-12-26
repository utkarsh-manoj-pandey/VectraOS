// SPDX-License-Identifier: GPL-3.0-or-later
// Files of Sheets: xlsx (both ways), ods (reading), csv and tsv, PDF.
#include "pdf.h"
#include "sheet.h"

#define HEAD       "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_MAIN    "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define NS_REL     "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define NS_PKG     "http://schemas.openxmlformats.org/package/2006/relationships"
#define safe(o, s) xsafe(o, s, -1)

// damaged files contain any number
static int whole(const char *s) {
    double v = strtod(s, NULL);
    return v >= 1e9 ? 1000000000 : v <= -1e9 ? -1000000000 : (int)v;
}

static int xint(const struct xn *n, const char *a, double d) {
    double v = xnum(n, a, d);
    return v >= 1e9 ? 1000000000 : v > -1e9 ? (int)v : -1000000000;
}

static const char *hex(color c) { return sfmt("FF%06X", c & 0xFFFFFF); }

// ---- xlsx: looks --------------------------------------------------------------------------------
static const char *const BUILTIN[50] = { [1] = "0",
    [2] = "0.00",
    [3] = "#,##0",
    [4] = "#,##0.00",
    [5] = "\"$\"#,##0;-\"$\"#,##0",
    [6] = "\"$\"#,##0;[Red]-\"$\"#,##0",
    [7] = "\"$\"#,##0.00;-\"$\"#,##0.00",
    [8] = "\"$\"#,##0.00;[Red]-\"$\"#,##0.00",
    [9] = "0%",
    [10] = "0.00%",
    [11] = "0.00E+00",
    [12] = "# ?/?",
    [13] = "# ?\?/??",
    [14] = "dd/mm/yyyy",
    [15] = "d-mmm-yy",
    [16] = "d-mmm",
    [17] = "mmm-yy",
    [18] = "h:mm AM/PM",
    [19] = "h:mm:ss AM/PM",
    [20] = "h:mm",
    [21] = "h:mm:ss",
    [22] = "dd/mm/yyyy h:mm",
    [37] = "#,##0;(#,##0)",
    [38] = "#,##0;[Red](#,##0)",
    [39] = "#,##0.00;(#,##0.00)",
    [40] = "#,##0.00;[Red](#,##0.00)",
    [41] = "#,##0;-#,##0;\"-\";@",
    [42] = "\"$\"#,##0;-\"$\"#,##0;\"-\";@",
    [43] = "#,##0.00;-#,##0.00;\"-\";@",
    [44] = "\"$\"#,##0.00;-\"$\"#,##0.00;\"-\";@",
    [45] = "mm:ss",
    [46] = "[h]:mm:ss",
    [47] = "mm:ss.0",
    [48] = "##0.0E+0",
    [49] = "@" };

struct xl {
    struct zipf *z;
    struct book *b;
    char **sst;
    int nsst, *xf, nxf, ndxf;
    struct xf *dxf;
    color theme[12];
    bool y1904;
};

static color xl_color(const struct xl *x, const struct xn *n) {
    static const u32 I[] = { 0, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0, 0xFFFFFF,
        0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080,
        0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF,
        0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC,
        0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600,
        0x666699, 0x969696, 0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333 };
    if (!n) return 0;
    const char *v;
    color c;
    if ((v = xa(n, "rgb"))) {
        int l = strlen(v);
        c = RGB(strtoul(l > 6 ? v + l - 6 : v, NULL, 16));
    } else if ((v = xa(n, "theme"))) {
        static const u8 M[] = { 1, 0, 3, 2 };
        int i = whole(v);
        if (i < 0 || i > 11) return 0;
        c = x->theme[i < 4 ? M[i] : i];
    } else if ((v = xa(n, "indexed"))) {
        int i = whole(v);
        if (i < 0 || i >= LEN(I)) return 0;
        c = RGB(I[i]);
    } else return 0;
    double t = xnum(n, "tint", 0);
    if (t) c = t < 0 ? mix(c, RGB(0), clampf(-t, 0, 1)) : mix(c, RGB(0xFFFFFF), clampf(t, 0, 1));
    return c | 0xFF000000;
}

static void xl_font(const struct xl *x, const struct xn *f, struct xf *o) {
#define FLAG(name) (xk(f, name) && !(xa(xk(f, name), "val") && strchr("0fn", *xa(xk(f, name), "val"))))
    if (FLAG("b")) o->fl |= C_BOLD;
    if (FLAG("i")) o->fl |= C_ITALIC;
    if (FLAG("strike")) o->fl |= C_STRIKE;
    if (FLAG("u")) o->fl |= C_UNDER;
    if (xk(f, "sz")) o->size = CLAMP((int)(xnum(xk(f, "sz"), "val", 11) * 2 + 0.5), 2, 250);
    o->col = xl_color(x, xk(f, "color"));
    if ((o->col & 0xFFFFFF) == 0) o->col = 0;
    const char *n = xa(xk(f, "name"), "val");
    if (n) o->font = bk_font(x->b, n);
#undef FLAG
}

static void xl_theme(struct xl *x) {
    static const u32 D[] = { 0, 0xFFFFFF, 0x44546A, 0xE7E6E6, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5,
        0x70AD47, 0x0563C1, 0x954F72 };
    static const char *const N[] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5",
        "accent6", "hlink", "folHlink" };
    for (int i = 0; i < 12; i++) x->theme[i] = RGB(D[i]);
    struct xml *t = zip_xml(x->z, "xl/theme/theme1.xml");
    if (!t) return;
    struct xn *s = xk(t->root, "theme/themeElements/clrScheme");
    for (int i = 0; i < 12; i++) {
        struct xn *k = xk(s, N[i]);
        const char *v = xa(xk(k, "srgbClr"), "val");
        if (!v) v = xa(xk(k, "sysClr"), "lastClr");
        if (v) x->theme[i] = RGB(strtoul(v, NULL, 16));
    }
    xml_free(t);
}

static void xl_styles(struct xl *x) {
    struct xml *t = zip_xml(x->z, "xl/styles.xml");
    x->xf = calloc(1, sizeof(int));
    x->nxf = 1;
    if (!t) return;
    struct book *b = x->b;
    struct xn *r = xk(t->root, "styleSheet");
    int n = 0;
    for (struct xn *k = xk(r, "cellXfs/xf"); k; k = xnext(k)) n++;
    if (n > 65000) n = 65000;
    free(x->xf);
    x->xf = calloc(n + 1, sizeof(int));
    x->nxf = MAX(n, 1);
    int i = 0, nf = 0, nl = 0, nb = 0;
    const struct xn **fo, **fi, **bo;
#define LIST(arr, cnt, path)                                            \
    for (struct xn *k = xk(r, path); k; k = xnext(k)) cnt++;            \
    arr = calloc(cnt + 1, sizeof(*arr));                                \
    {                                                                   \
        int q = 0;                                                      \
        for (struct xn *k = xk(r, path); k; k = xnext(k)) arr[q++] = k; \
    }
    LIST(fo, nf, "fonts/font")
    LIST(fi, nl, "fills/fill")
    LIST(bo, nb, "borders/border")
#undef LIST
    for (struct xn *k = xk(r, "cellXfs/xf"); k && i < n; k = xnext(k), i++) {
        struct xf o = { .size = 22 };
        int f = xint(k, "fontId", 0), l = xint(k, "fillId", 0), d = xint(k, "borderId", 0), m = xint(k, "numFmtId", 0);
        if (f >= 0 && f < nf) xl_font(x, fo[f], &o);
        const char *code = NULL;
        for (struct xn *q = xk(r, "numFmts/numFmt"); q; q = xnext(q))
            if (xnum(q, "numFmtId", -1) == m) code = xa(q, "formatCode");
        if (!code && m > 0 && m < 50) code = BUILTIN[m];
        if (m == 14 && month_first) code = "mm/dd/yyyy";
        o.fmt = fmt_id(b, code);
        if (l >= 0 && l < nl) {
            struct xn *p = xk(fi[l], "patternFill");
            const char *pt = xa(p, "patternType");
            if (pt && !strcmp(pt, "solid")) o.bg = xl_color(x, xk(p, "fgColor"));
            else if (pt && !strcmp(pt, "gray125")) {
            } else if (pt && strcmp(pt, "none")) {
                color fg = xl_color(x, xk(p, "fgColor")), bg = xl_color(x, xk(p, "bgColor"));
                o.bg = mix(bg ? bg : RGB(0xFFFFFF), fg ? fg : RGB(0), 0.35f);
            }
            struct xn *g = xk(fi[l], "gradientFill/stop/color");
            if (g) o.bg = xl_color(x, g);
        }
        if (d >= 0 && d < nb) {
            static const char *const S[] = { "top", "right", "bottom", "left" };
            for (int s = 0; s < 4; s++) {
                struct xn *q = xk(bo[d], S[s]);
                const char *st = xa(q, "style");
                if (!st || !strcmp(st, "none")) continue;
                o.b[s] = !strcmp(st, "double")                        ? 4
                    : strcasestr(st, "dash") || !strcmp(st, "dotted") ? 3
                    : !strcmp(st, "medium") || !strcmp(st, "thick")   ? 2
                                                                      : 1;
                color c = xl_color(x, xk(q, "color"));
                if (c && !o.bc) o.bc = c;
            }
        }
        struct xn *a = xk(k, "alignment");
        const char *h = xa(a, "horizontal"), *v = xa(a, "vertical"), *w = xa(a, "wrapText");
        if (h)
            o.align = !strcmp(h, "left") || !strcmp(h, "justify") ? CA_LEFT
                : !strncmp(h, "center", 6)                        ? CA_CENTER
                : !strcmp(h, "right")                             ? CA_RIGHT
                                                                  : CA_AUTO;
        if (v) o.valign = !strcmp(v, "top") ? CV_TOP : !strcmp(v, "center") ? CV_MIDDLE : CV_BOTTOM;
        o.wrap = w && (*w == '1' || *w == 't');
        o.indent = CLAMP(xint(a, "indent", 0), 0, 15);
        if (!i) {
            b->xf[0] = o;
            x->xf[0] = 0;
        } else x->xf[i] = xf_id(b, o);
    }
    for (struct xn *k = xk(r, "dxfs/dxf"); k && x->ndxf < 2000; k = xnext(k)) {
        x->dxf = realloc(x->dxf, (x->ndxf + 1) * sizeof(*x->dxf));
        struct xf o = { 0 };
        if (xk(k, "font")) o.col = xl_color(x, xk(k, "font/color"));
        struct xn *p = xk(k, "fill/patternFill");
        o.bg = xl_color(x, xk(p, "bgColor"));
        if (!o.bg) o.bg = xl_color(x, xk(p, "fgColor"));
        x->dxf[x->ndxf++] = o;
    }
    free(fo);
    free(fi);
    free(bo);
    xml_free(t);
}

// ---- xlsx: cells. Tables can be large, so they are read word by word and never become a tree ----
struct stag {
    const char *n;
    int nn, na;
    bool close, self;
    struct {
        const char *n, *v;
        int nn, vn;
    } a[12];
    const char *end;
};

static const char *next_tag(const char *p, const char *e, struct stag *t) {
    while (p < e && *p != '<') p++;
    if (p >= e) return NULL;
    t->na = 0;
    t->self = false;
    p++;
    t->close = p < e && *p == '/';
    if (t->close) p++;
    const char *s = p;
    while (p < e && !strchr(" \t\r\n/>", *p)) {
        if (*p == ':') s = p + 1;
        p++;
    }
    t->n = s;
    t->nn = p - s;
    while (p < e && *p != '>') {
        if (*p == '/') {
            t->self = true;
            p++;
            continue;
        }
        if (isspace((u8)*p)) {
            p++;
            continue;
        }
        s = p;
        while (p < e && *p != '=' && *p != '>' && !isspace((u8)*p)) p++;
        int n = p - s;
        while (p < e && *p != '"' && *p != '\'' && *p != '>') p++;
        if (p >= e || *p == '>') break;
        char q = *p++;
        const char *v = p;
        while (p < e && *p != q) p++;
        if (t->na < 12) {
            t->a[t->na].n = s;
            t->a[t->na].nn = n;
            t->a[t->na].v = v;
            t->a[t->na++].vn = p - v;
        }
        if (p < e) p++;
    }
    if (p >= e) return NULL;
    t->end = p + 1;
    return p + 1;
}

static bool is_tag(const struct stag *t, const char *n) { return t->nn == strlen(n) && !memcmp(t->n, n, t->nn); }

static bool tag_at(const struct stag *t, const char *n, char *o, int size) {
    for (int i = 0; i < t->na; i++)
        if (t->a[i].nn == strlen(n) && !memcmp(t->a[i].n, n, t->a[i].nn)) {
            snprintf(o, size, "%.*s", t->a[i].vn, t->a[i].v);
            return true;
        }
    *o = 0;
    return false;
}

static char *inner(const char *from, const char *to) {
    char *s = strndup(from, to - from);
    return xml_decode(s);
}

static bool known(const char *src) {
    struct tok t;
    int at = 0;
    for (;;) {
        at = fm_tok(src, at, &t);
        if (t.t == TK_END) return fm_ok(src, NULL, 0);
        if (t.t == TK_BAD) return false;
        if (t.t == TK_FUNC && !func_find(src + t.a, t.b - t.a)) return false;
    }
}

static char *plain_src(const char *s) {
    struct str o = { 0 };
    bool q = false;
    for (; *s; s++) {
        if (*s == '"') q = !q;
        if (!q && !strncmp(s, "_xlfn.", 6)) {
            s += 5;
            continue;
        }
        if (!q && !strncmp(s, "_xlws.", 6)) {
            s += 5;
            continue;
        }
        if (!q && !strncmp(s, "_xlfn_", 6)) {
            s += 5;
            continue;
        }
        put(&o, s, 1);
    }
    if (!o.b) put(&o, "", 0);
    return o.b;
}

struct shared {
    int si, r, c;
    char *src;
};

static void xl_cells(struct xl *x, struct ws *w, const char *p, const char *e) {
    struct book *b = x->b;
    struct stag t;
    int r = -1, c = -1;
    char v[80];
    struct shared *sh = NULL;
    int nsh = 0, csh = 0;
    long total = 0;
    while ((p = next_tag(p, e, &t))) {
        if (t.close) continue;
        if (is_tag(&t, "row")) {
            r = tag_at(&t, "r", v, sizeof(v)) ? whole(v) - 1 : r + 1;
            c = -1;
            if (r < 0 || r >= MAXROW) {
                r = -1;
                continue;
            }
            int s = tag_at(&t, "s", v, sizeof(v)) ? whole(v) : 0;
            bool cust = tag_at(&t, "customFormat", v, sizeof(v)) && (*v == '1' || *v == 't'),
                 hid = tag_at(&t, "hidden", v, sizeof(v)) && (*v == '1' || *v == 't'),
                 ch = tag_at(&t, "customHeight", v, sizeof(v)) && (*v == '1' || *v == 't');
            float ht = tag_at(&t, "ht", v, sizeof(v)) ? atof(v) : 0;
            if ((cust && s > 0 && s < x->nxf) || hid || (ch && ht > 0)) {
                struct wrow *q = own_row(w, r);
                if (cust && s > 0 && s < x->nxf) q->xf = x->xf[s];
                q->hidden = hid;
                if (ch && ht > 0) q->h = MIN(ht, 800);
            }
            continue;
        }
        if (!is_tag(&t, "c") || r < 0) continue;
        struct area g;
        c = tag_at(&t, "r", v, sizeof(v)) && area_parse(v, &g) && g.r0 == r ? g.c0 : c + 1;
        if (c >= MAXCOL || ++total > 20000000) continue;
        int s = tag_at(&t, "s", v, sizeof(v)) ? whole(v) : 0;
        s = s > 0 && s < x->nxf ? x->xf[s] : 0;
        char type[12];
        tag_at(&t, "t", type, sizeof(type));
        struct wcell *k;
        if (t.self) {
            if (s || xf_at(w, r, c)) {
                k = cell_own(w, r, c);
                k->xf = s;
            }
            continue;
        }
        char *val = NULL, *src = NULL;
        bool str = false;
        struct str rich = { 0 };
        const char *q = p;
        while ((q = next_tag(q, e, &t))) {
            if (t.close) {
                if (is_tag(&t, "c")) break;
                continue;
            }
            if (is_tag(&t, "v") && !t.self) {
                const char *z = memchr(q, '<', e - q);
                if (!z) z = e;
                free(val);
                val = inner(q, z);
                q = z;
            } else if (is_tag(&t, "t") && !t.self) {
                const char *z = memchr(q, '<', e - q);
                if (!z) z = e;
                char *u = inner(q, z);
                put(&rich, u, -1);
                free(u);
                q = z;
                str = true;
            } else if (is_tag(&t, "f")) {
                char ty[12], si[16];
                tag_at(&t, "t", ty, sizeof(ty));
                bool share = !strcmp(ty, "shared");
                int id = tag_at(&t, "si", si, sizeof(si)) ? whole(si) : -1;
                char *u = NULL;
                if (!t.self) {
                    const char *z = memchr(q, '<', e - q);
                    if (!z) z = e;
                    u = inner(q, z);
                    q = z;
                }
                if (u && *u) {
                    free(src);
                    src = plain_src(u);
                    if (share && id >= 0) {
                        if (nsh == csh) sh = realloc(sh, (csh = csh * 2 + 16) * sizeof(*sh));
                        sh[nsh++] = (struct shared){ id, r, c, strdup(src) };
                    }
                } else if (share)
                    for (int i = nsh - 1; i >= 0; i--)
                        if (sh[i].si == id) {
                            struct shift m = { .kind = SH_COPY, .dr = r - sh[i].r, .dc = c - sh[i].c };
                            free(src);
                            src = fm_shift(sh[i].src, &m);
                            if (!src) src = strdup(sh[i].src);
                            break;
                        }
                free(u);
            }
        }
        struct val o = { 0 };
        if (str) {
            o.t = V_TEXT;
            o.s = rich.b ? rich.b : "";
        } else if (val) {
            if (!strcmp(type, "s")) {
                int i = whole(val);
                if (i >= 0 && i < x->nsst) {
                    o.t = V_TEXT;
                    o.s = x->sst[i];
                }
            } else if (!strcmp(type, "str")) {
                o.t = V_TEXT;
                o.s = val;
            } else if (!strcmp(type, "b")) {
                o.t = V_BOOL;
                o.n = *val == '1' || *val == 't';
            } else if (!strcmp(type, "e")) {
                o = typed(val, NULL);
                if (o.t != V_ERR) {
                    o.t = V_ERR;
                    o.n = E_VALUE;
                }
            } else if (!strcmp(type, "d")) {
                o = typed(val, NULL);
            } else if (*val) {
                o.t = V_NUM;
                o.n = strtod(val, NULL);
                if (!isfinite(o.n)) o.n = 0;
                if (x->y1904 && fmt_date(b->fmt[b->xf[s].fmt])) o.n += 1462;
            }
        }
        if (src && known(src)) {
            cell_formula(w, r, c, src);
            cell_own(w, r, c)->xf = s;
        } else {
            if (src) b->lost |= SL_FORMULAS;
            if (o.t != V_NONE) cell_set(w, r, c, o);
            if (o.t != V_NONE || s || xf_at(w, r, c)) cell_own(w, r, c)->xf = s;
        }
        free(val);
        free(src);
        free(rich.b);
        if (!q) break;
        p = q;
    }
    for (int i = 0; i < nsh; i++) free(sh[i].src);
    free(sh);
}

static bool ref_area(struct book *b, const char *f, int *sh, struct area *g) {
    struct tok t;
    while (f && (*f == '(' || *f == '=')) f++;
    if (!f) return false;
    int e = fm_tok(f, 0, &t);
    if (t.t != TK_REF || (f[e] && f[e] != ')')) return false;
    if (t.shn) {
        char nm[140];
        int n = 0;
        for (int i = t.sha + (f[t.sha] == '\''); i < t.sha + t.shn - (f[t.sha] == '\'') && n < 138; i++) {
            nm[n++] = f[i];
            if (f[i] == '\'') i++;
        }
        nm[n] = 0;
        *sh = ws_find(b, nm, -1);
        if (*sh < 0) return false;
    }
    *g = t.g;
    return true;
}

static void grow(struct area *g, struct area h, bool *have) {
    if (!*have) {
        *g = h;
        *have = true;
        return;
    }
    g->r0 = MIN(g->r0, h.r0);
    g->c0 = MIN(g->c0, h.c0);
    g->r1 = MAX(g->r1, h.r1);
    g->c1 = MAX(g->c1, h.c1);
}

static void rich_line(const struct xn *n, char *o, int size) {
    struct str s = { 0 };
    for (struct xn *p = xk(n, "tx/rich/p"); p; p = xnext(p)) {
        if (s.n) put(&s, " ", 1);
        for (struct xn *r = p->kid; r; r = r->next)
            if (r->name && (!strcmp(r->name, "r") || !strcmp(r->name, "fld"))) xtext(xk(r, "t"), &s);
    }
    if (!s.n && xk(n, "tx/strRef/strCache/pt/v")) xtext(xk(n, "tx/strRef/strCache/pt/v"), &s);
    snprintf(o, size, "%s", s.b ? s.b : "");
    free(s.b);
}

static const struct {
    const char *n;
    int k;
} GROUPS[] = { { "barChart", CH_COLUMN }, { "bar3DChart", CH_COLUMN }, { "lineChart", CH_LINE },
    { "line3DChart", CH_LINE }, { "areaChart", CH_AREA }, { "area3DChart", CH_AREA }, { "pieChart", CH_PIE },
    { "pie3DChart", CH_PIE }, { "doughnutChart", CH_DONUT }, { "scatterChart", CH_SCATTER } };

static void chart_opts(struct chart *k, struct xn *c, struct xn *g, struct xn *pa, int kind) {
    const char *bd = xa(xk(g, "barDir"), "val"), *gr = xa(xk(g, "grouping"), "val");
    if (kind == CH_COLUMN && bd && !strcmp(bd, "bar")) k->kind = CH_BAR;
    k->stacked = gr && strcasestr(gr, "stacked");
    k->legend = xk(c, "legend");
    const char *lv = xa(xk(g, "ser/dLbls/showVal"), "val"), *lp = xa(xk(g, "ser/dLbls/showPercent"), "val");
    if (!lv) lv = xa(xk(g, "dLbls/showVal"), "val");
    if (!lp) lp = xa(xk(g, "dLbls/showPercent"), "val");
    k->labels = (lv && *lv == '1') || (lp && *lp == '1');
    const char *sm = xa(xk(g, "ser/smooth"), "val");
    k->smooth = sm && *sm == '1';
    rich_line(xk(c, "title"), k->title, sizeof(k->title));
    struct xn *cx = xk(pa, "catAx");
    if (!cx) cx = xk(pa, "dateAx");
    rich_line(xk(kind == CH_SCATTER ? pa : cx, kind == CH_SCATTER ? "valAx/title" : "title"), k->xt, sizeof(k->xt));
    struct xn *va = xk(pa, "valAx");
    if (kind == CH_SCATTER && va) va = xnext(va);
    rich_line(xk(va, "title"), k->yt, sizeof(k->yt));
    const char *fc = xa(xk(g, "ser/spPr/solidFill/srgbClr"), "val");
    if (!fc) fc = xa(xk(g, "ser/spPr/ln/solidFill/srgbClr"), "val");
    if (!fc) fc = xa(xk(g, "ser/dPt/spPr/solidFill/srgbClr"), "val");
    if (fc)
        for (int i = 0; i < NPALETTE; i++)
            if ((chart_colors[i][0] & 0xFFFFFF) == strtoul(fc, NULL, 16)) k->palette = i;
}

static struct chart *xl_chart(struct xl *x, int sh, const char *part) {
    struct xml *t = zip_xml(x->z, part);
    if (!t) return NULL;
    struct xn *c = xk(t->root, "chartSpace/chart"), *pa = xk(c, "plotArea");
    struct xn *g = NULL;
    int kind = 0, groups = 0;
    for (int i = 0; i < LEN(GROUPS); i++)
        if (xk(pa, GROUPS[i].n)) {
            if (!g) {
                g = xk(pa, GROUPS[i].n);
                kind = GROUPS[i].k;
            }
            groups++;
        }
    struct chart *k = NULL;
    if (!g || groups > 1) goto done;
    struct area all = { 0 }, v0 = { 0 };
    bool have = false, first = true, names = false, cats = false, ok = true;
    int at = sh;
    for (struct xn *s = xk(g, "ser"); s; s = xnext(s)) {
        struct area a;
        int q = sh;
        const char *f;
        struct str o = { 0 };
#define REF(path)                      \
    ({                                 \
        o.n = 0;                       \
        if (o.b) *o.b = 0;             \
        xtext(xk(s, path), &o);        \
        f = o.n ? o.b : NULL;          \
        q = sh;                        \
        f &&ref_area(x->b, f, &q, &a); \
    })
        const char *vp = kind == CH_SCATTER ? "yVal/numRef/f" : "val/numRef/f";
        if (!REF(vp)) ok = false;
        else {
            if (first) {
                v0 = a;
                at = q;
            } else if (q != at) ok = false;
            grow(&all, a, &have);
        }
        if (REF("tx/strRef/f") && q == at) {
            grow(&all, a, &have);
            names = true;
        }
        if (REF(kind == CH_SCATTER ? "xVal/numRef/f" : "cat/strRef/f") || (kind != CH_SCATTER && REF("cat/numRef/f")) ||
            (kind == CH_SCATTER && REF("xVal/strRef/f"))) {
            if (q == at) {
                grow(&all, a, &have);
                cats = true;
            }
        }
        first = false;
        free(o.b);
    }
    if (!ok || !have || (all.r1 - all.r0 + 1.0) * (all.c1 - all.c0 + 1) > 400000) goto done;
    k = calloc(1, sizeof(*k));
    k->ref = 1;
    k->kind = kind;
    k->sh = at;
    k->data = all;
    k->by_row = v0.r0 == v0.r1 && v0.c1 > v0.c0;
    if (kind == CH_SCATTER) cats = false;
    k->head_row = k->by_row ? cats : names;
    k->head_col = k->by_row ? names : cats;
    chart_opts(k, c, g, pa, kind);
    if (xk(c, "title") && !*k->title && !k->by_row && k->head_row && all.c1 - all.c0 == k->head_col) {
        struct val v;
        cell_text(x->b, at, all.r0, all.c1, k->title, sizeof(k->title), NULL, &v);
    }

done:
    xml_free(t);
    if (!k) x->b->lost |= SL_CHARTS;
    return k;
}

// strCache, numCache or the literals; the number of values
static int cached(const struct xn *n, char (*o)[60], double *v, int max) {
    struct xn *q = xk(n, "strRef/strCache");
    if (!q) q = xk(n, "numRef/numCache");
    if (!q) q = xk(n, "strLit");
    if (!q) q = xk(n, "numLit");
    if (!q) q = xk(n, "multiLvlStrRef/multiLvlStrCache/lvl");
    if (!q) return 0;
    int k = CLAMP(xint(xk(n, "multiLvlStrRef/multiLvlStrCache") ? xk(n, "multiLvlStrRef/multiLvlStrCache/ptCount")
                                                                : xk(q, "ptCount"),
                      "val", 0),
        0, max);
    for (int i = 0; i < k; i++) {
        if (o) *o[i] = 0;
        if (v) v[i] = NAN;
    }
    for (struct xn *p = xk(q, "pt"); p; p = xnext(p)) {
        int i = xint(p, "idx", -1);
        if (i < 0 || i >= max) continue;
        k = MAX(k, i + 1);
        struct str t = { 0 };
        xtext(xk(p, "v"), &t);
        if (o) snprintf(o[i], 60, "%s", t.b ? t.b : "");
        if (v) {
            char *e;
            double d = t.b ? strtod(t.b, &e) : NAN;
            v[i] = t.b && e != t.b && isfinite(d) ? d : NAN;
        }
        free(t.b);
    }
    return k;
}

struct chart *chart_read(const char *text, size_t n, struct book *b) {
    struct xml *t = xml_parse(text, n);
    if (!t) return NULL;
    struct xn *c = xk(t->root, "chartSpace/chart"), *pa = xk(c, "plotArea"), *g = NULL;
    int kind = 0, s = 0, np = 0;
    enum { MAXP = 2000 };
    char (*cat)[60] = malloc(MAXP * 60);
    double *v = malloc(MAXP * sizeof(double));
    struct ws *w = own_ws(b, 0);
    struct chart *k = NULL;
    bool names = false, cats = false, scat = false;
    color own[8] = { 0 };
    for (int i = 0; i < LEN(GROUPS); i++) {
        struct xn *q = xk(pa, GROUPS[i].n);
        if (!q) continue;
        if (!g) {
            g = q;
            kind = GROUPS[i].k;
            scat = kind == CH_SCATTER;
        }
        for (struct xn *e = xk(q, "ser"); e && s < 100; e = xnext(e)) {
            char nm[1][60] = { "" };
            if (cached(xk(e, "tx"), nm, NULL, 1) || xk(e, "tx/v")) {
                if (!*nm[0]) {
                    struct str o = { 0 };
                    xtext(xk(e, "tx/v"), &o);
                    snprintf(nm[0], 60, "%s", o.b ? o.b : "");
                    free(o.b);
                }
                names |= *nm[0] != 0;
                cell_set(w, 0, s + 1, (struct val){ .t = V_TEXT, .s = nm[0], .n = 0 });
            }
            if (!s) {
                int m = scat ? cached(xk(e, "xVal"), NULL, v, MAXP) : cached(xk(e, "cat"), cat, NULL, MAXP);
                for (int j = 0; j < m; j++) {
                    if (scat) {
                        if (!isnan(v[j])) cell_set(w, j + 1, 0, (struct val){ .t = V_NUM, .n = v[j] });
                    } else if (*cat[j]) cell_type(b, 0, j + 1, 0, cat[j]);
                }
                cats = m > 0;
            }
            int m = cached(xk(e, scat ? "yVal" : "val"), NULL, v, MAXP);
            np = MAX(np, m);
            for (int j = 0; j < m; j++)
                if (!isnan(v[j])) cell_set(w, j + 1, s + 1, (struct val){ .t = V_NUM, .n = v[j] });
            const char *fc = xa(xk(e, "spPr/solidFill/srgbClr"), "val");
            if (!fc) fc = xa(xk(e, "spPr/ln/solidFill/srgbClr"), "val");
            if (s < 8 && fc) own[s] = RGB(strtoul(fc, NULL, 16) & 0xFFFFFF);
            s++;
        }
        if (scat || kind == CH_PIE || kind == CH_DONUT) break;
    }
    if (g && s && np) {
        k = calloc(1, sizeof(*k));
        k->ref = 1;
        k->kind = kind;
        k->head_row = names;
        k->head_col = cats && !scat;
        k->data = (struct area){ names ? 0 : 1, cats ? 0 : 1, np, s };
        chart_opts(k, c, g, pa, kind);
        if (xk(c, "title") && !*k->title && s == 1 && names) {
            struct val t1;
            cell_text(b, 0, 0, 1, k->title, sizeof(k->title), NULL, &t1);
        }
        if (kind == CH_PIE || kind == CH_DONUT)
            for (struct xn *p = xk(g, "ser/dPt"); p; p = xnext(p)) {
                int i = xint(xk(p, "idx"), "val", 9);
                const char *fc = xa(xk(p, "spPr/solidFill/srgbClr"), "val");
                if (i >= 0 && i < 8 && fc) own[i] = RGB(strtoul(fc, NULL, 16) & 0xFFFFFF);
            }
        if (own[0]) {
            for (int i = 0; i < 8; i++) k->own[i] = own[i] ? own[i] : chart_colors[0][i];
        }
        const char *tc = xa(xk(t->root, "chartSpace/txPr/p/pPr/defRPr/solidFill/srgbClr"), "val");
        if (tc) k->ink = RGB(strtoul(tc, NULL, 16) & 0xFFFFFF);
    }
    free(cat);
    free(v);
    xml_free(t);
    return k;
}

static double emu(const struct xn *n, const char *path) {
    struct str o = { 0 };
    xtext(xk(n, path), &o);
    double v = o.b ? atof(o.b) : 0;
    free(o.b);
    return v;
}

static void xl_drawing(struct xl *x, int sh, const char *part) {
    struct xml *t = zip_xml(x->z, part), *rels = t ? rels_for(x->z, part) : NULL;
    if (!t) return;
    struct book *b = x->b;
    pos_ready(b, sh);
    struct ws *w = b->s[sh];
    struct xn *root = xk(t->root, "wsDr");
    for (struct xn *a = root ? root->kid : NULL; a; a = a->next) {
        if (!a->name || !strstr(a->name, "Anchor")) continue;
        struct xn *gf = xk(a, "graphicFrame");
        if (!gf) {
            if (xk(a, "pic") || xk(a, "sp") || xk(a, "grpSp") || xk(a, "AlternateContent")) b->lost |= SL_PICTURES;
            continue;
        }
        const char *id = xa(xk(gf, "graphic/graphicData/chart"), "r:id"), *cp = rel_of(rels, id, "xl/drawings");
        if (!cp) {
            b->lost |= SL_CHARTS;
            continue;
        }
        struct chart *k = xl_chart(x, sh, cp);
        if (!k) continue;
        struct xn *f = xk(a, "from"), *to = xk(a, "to"), *ext = xk(a, "ext"), *pos = xk(a, "pos");
        if (f) {
            k->x = col_x(CLAMP((int)emu(f, "col"), 0, MAXCOL - 1)) + emu(f, "colOff") / 12700;
            k->y = row_y(CLAMP((int)emu(f, "row"), 0, MAXROW - 1)) + emu(f, "rowOff") / 12700;
        } else if (pos) {
            k->x = xnum(pos, "x", 0) / 12700;
            k->y = xnum(pos, "y", 0) / 12700;
        }
        if (to) {
            k->w = col_x(CLAMP((int)emu(to, "col"), 0, MAXCOL - 1)) + emu(to, "colOff") / 12700 - k->x;
            k->h = row_y(CLAMP((int)emu(to, "row"), 0, MAXROW - 1)) + emu(to, "rowOff") / 12700 - k->y;
        } else if (ext) {
            k->w = xnum(ext, "cx", 0) / 12700;
            k->h = xnum(ext, "cy", 0) / 12700;
        }
        k->w = clampf(k->w, 80, 3000);
        k->h = clampf(k->h, 60, 3000);
        k->x = MAX(0, k->x);
        k->y = MAX(0, k->y);
        w->ch = realloc(w->ch, (w->nch + 1) * sizeof(*w->ch));
        w->ch[w->nch++] = k;
    }
    xml_free(t);
    xml_free(rels);
}

static bool number(const char *s, double *d) {
    while (s && *s == ' ') s++;
    if (!s || !*s) return false;
    char *e;
    *d = strtod(s, &e);
    while (*e == ' ') e++;
    return !*e && isfinite(*d);
}

static void xl_rules(struct xl *x, struct ws *w, struct xn *root) {
    for (struct xn *f = xk(root, "conditionalFormatting"); f; f = xnext(f)) {
        const char *ref = xa(f, "sqref");
        if (!ref) continue;
        for (struct xn *r = xk(f, "cfRule"); r; r = xnext(r)) {
            struct cond q = { 0 };
            const char *ty = xa(r, "type"), *op = xa(r, "operator");
            int d = xint(r, "dxfId", -1);
            if (d >= 0 && d < x->ndxf) {
                q.col = x->dxf[d].col;
                q.bg = x->dxf[d].bg;
            }
            struct str a = { 0 }, c = { 0 };
            struct xn *fo = xk(r, "formula");
            xtext(fo, &a);
            if (fo && xnext(fo)) xtext(xnext(fo), &c);
            bool ok = true;
            if (!ty) ok = false;
            else if (!strcmp(ty, "cellIs")) {
                bool n = number(a.b, &q.a);
                if (!op) ok = false;
                else if (!strcmp(op, "greaterThan") && n) q.kind = CF_GREATER;
                else if (!strcmp(op, "lessThan") && n) q.kind = CF_LESS;
                else if (!strcmp(op, "between") && n && number(c.b, &q.b)) q.kind = CF_BETWEEN;
                else if (!strcmp(op, "equal")) {
                    q.kind = CF_EQUAL;
                    if (!n) {
                        int l = a.b ? strlen(a.b) : 0;
                        if (l > 2 && a.b[0] == '"') snprintf(q.text, sizeof(q.text), "%.*s", l - 2, a.b + 1);
                        else ok = false;
                    }
                } else ok = false;
            } else if (!strcmp(ty, "containsText") && xa(r, "text")) {
                q.kind = CF_TEXT;
                snprintf(q.text, sizeof(q.text), "%s", xa(r, "text"));
            } else if (!strcmp(ty, "duplicateValues")) q.kind = CF_DOUBLE;
            else if (!strcmp(ty, "top10") && !xa(r, "bottom") && !xa(r, "percent")) {
                q.kind = CF_TOP;
                q.a = xnum(r, "rank", 10);
            } else if (!strcmp(ty, "colorScale")) {
                q.kind = CF_SCALE;
                struct xn *k = xk(r, "colorScale/color");
                q.col = xl_color(x, k);
                while (k && xnext(k)) k = xnext(k);
                q.bg = xl_color(x, k);
            } else if (!strcmp(ty, "dataBar")) {
                q.kind = CF_BARS;
                q.bg = xl_color(x, xk(r, "dataBar/color"));
                if (!q.bg) q.bg = RGB(0x257DE0);
            } else ok = false;
            free(a.b);
            free(c.b);
            if (!ok) {
                x->b->lost |= SL_RULES;
                continue;
            }
            for (const char *p = ref; *p;) {
                int l = strcspn(p, " ");
                char g[60];
                snprintf(g, sizeof(g), "%.*s", l, p);
                p += l;
                while (*p == ' ') p++;
                if (!area_parse(g, &q.g) || w->ncf >= 500) continue;
                w->cf = realloc(w->cf, (w->ncf + 1) * sizeof(*w->cf));
                w->cf[w->ncf++] = q;
            }
        }
    }
}

static void xl_filter(struct book *b, int sh, struct xn *af) {
    struct ws *w = b->s[sh];
    const char *ref = xa(af, "ref");
    if (!ref || !area_parse(ref, &w->filter)) return;
    w->filtering = true;
    struct area g = area_clip(w, w->filter);
    char t[600];
    for (struct xn *c = xk(af, "filterColumn"); c; c = xnext(c)) {
        struct xn *f = xk(c, "filters");
        int col = w->filter.c0 + xint(c, "colId", 0);
        if (!f || col > w->filter.c1) {
            b->lost |= SL_RULES;
            continue;
        }
        struct filt q = { .col = col };
        const char *bl = xa(f, "blank");
        q.blank = !(bl && *bl == '1');
        struct str hide = { 0 };
        bool any = false;
        for (int r = g.r0 + 1; r <= g.r1; r++) {
            struct val v;
            cell_text(b, sh, r, col, t, sizeof(t), NULL, &v);
            for (char *p = t; *p; p++)
                if (*p == '\n') *p = ' ';
            if (!*t) {
                any |= q.blank;
                continue;
            }
            bool show = false;
            for (struct xn *k = xk(f, "filter"); k && !show; k = xnext(k)) {
                const char *s = xa(k, "val");
                show = s && (!strcasecmp(s, t) || (v.t == V_NUM && !strcmp(s, num_str(v.n))));
            }
            struct filt z = { .hide = hide.b ? hide.b : "" };
            if (show || filter_hides(&z, t)) continue;
            put(&hide, t, -1);
            put(&hide, "\n", 1);
            any = true;
        }
        if (!any) {
            free(hide.b);
            continue;
        }
        q.hide = hide.b ? hide.b : strdup("");
        w->flt = realloc(w->flt, (w->nflt + 1) * sizeof(*w->flt));
        w->flt[w->nflt++] = q;
    }
    if (!w->nflt) return;
    for (int r = g.r0 + 1; r <= MIN(g.r1, w->nrow - 1); r++)
        if (w->row[r]) w->row[r]->hidden = false;
    filter_run(b, sh);
}

static void xl_sheet(struct xl *x, int sh, const char *part) {
    size_t n;
    char *s = zip_get(x->z, part, &n);
    if (!s) return;
    struct book *b = x->b;
    struct ws *w = b->s[sh];
    char *a = NULL, *z = NULL;
    struct stag t;
    const char *p = s, *e = s + n;
    while ((p = next_tag(p, e, &t)))
        if (is_tag(&t, "sheetData")) {
            if (!t.close) {
                if (t.self) break;
                a = (char *)p;
            } else {
                z = (char *)t.n;
                while (z > s && *z != '<') z--;
                break;
            }
        }
    if (a && !z) z = s + n;
    struct str rest = { 0 };
    if (a) {
        put(&rest, s, a - s);
        put(&rest, z, s + n - z);
    } else put(&rest, s, n);
    struct xml *q = xml_parse(rest.b, rest.n);
    free(rest.b);
    struct xn *r = q ? xk(q->root, "worksheet") : NULL, *k;
    if ((k = xk(r, "sheetPr/tabColor"))) w->tab = xl_color(x, k);
    if ((k = xk(r, "sheetFormatPr"))) {
        w->dh = clampf(xnum(k, "defaultRowHeight", 15), 6, 200);
        double cw = xnum(k, "defaultColWidth", 0);
        w->dw = cw > 0 ? clampf(cw * 5.25, 10, 800) : 48;
    } else {
        w->dh = 15;
        w->dw = 48;
    }
    if ((k = xk(r, "sheetViews/sheetView"))) {
        const char *g = xa(k, "showGridLines");
        w->nolines = g && (*g == '0' || *g == 'f');
        w->zoom = clampf(xnum(k, "zoomScale", 100) / 100, 0.4f, 3);
        struct xn *f = xk(k, "pane");
        const char *st = xa(f, "state");
        if (st && !strncmp(st, "frozen", 6)) {
            w->fc = CLAMP(xint(f, "xSplit", 0), 0, 50);
            w->fr = CLAMP(xint(f, "ySplit", 0), 0, 200);
        }
        for (struct xn *l = xk(k, "selection"); l; l = xnext(l)) {
            struct area g;
            const char *ac = xa(l, "activeCell");
            if (ac && area_parse(ac, &g)) {
                w->cr = w->ar = g.r0;
                w->cc = w->ac = g.c0;
            }
        }
    }
    for (k = xk(r, "cols/col"); k; k = xnext(k)) {
        int c0 = CLAMP(xint(k, "min", 1) - 1, 0, MAXCOL - 1), c1 = CLAMP(xint(k, "max", 1) - 1, c0, MAXCOL - 1),
            st = xnum(k, "style", 0);
        float wd = xnum(k, "width", 0) * 5.25;
        const char *h = xa(k, "hidden"), *cu = xa(k, "customWidth");
        struct wcol o = { .w = wd > 0 && (cu || wd != w->dw) ? clampf(wd, 2, 1500) : 0,
            .xf = st > 0 && st < x->nxf ? x->xf[st] : 0,
            .hidden = h && (*h == '1' || *h == 't') };
        if (c1 >= 300 && !o.xf && !o.hidden && c1 == MAXCOL - 1) {
            if (o.w) w->dw = o.w;
            continue;
        }
        if (c1 >= w->ncol) {
            w->col = realloc(w->col, (c1 + 1) * sizeof(*w->col));
            memset(w->col + w->ncol, 0, (c1 + 1 - w->ncol) * sizeof(*w->col));
            w->ncol = c1 + 1;
        }
        for (int c = c0; c <= c1; c++) w->col[c] = o;
    }
    if (a) xl_cells(x, w, a, z);
    free(s);
    for (k = xk(r, "mergeCells/mergeCell"); k; k = xnext(k)) {
        struct area g;
        const char *f = xa(k, "ref");
        if (!f || !area_parse(f, &g) || (g.r0 == g.r1 && g.c0 == g.c1)) continue;
        bool bad = false;
        if (w->njoin < 3000)
            for (int i = 0; i < w->njoin && !bad; i++)
                bad = w->join[i].r0 <= g.r1 && g.r0 <= w->join[i].r1 && w->join[i].c0 <= g.c1 && g.c0 <= w->join[i].c1;
        if (bad) continue;
        w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
        w->join[w->njoin++] = g;
    }
    if (xk(r, "dataValidations")) b->lost |= SL_LISTS;
    if (xk(r, "hyperlinks")) b->lost |= SL_LINKS;
    if (xk(r, "extLst//sparklineGroups")) b->lost |= SL_CHARTS;
    xl_rules(x, w, r);
    struct xml *rels = rels_for(x->z, part);
    for (struct xn *l = rels ? xk(rels->root, "Relationships/Relationship") : NULL; l; l = xnext(l)) {
        const char *ty = xa(l, "Type");
        if (ty && (strstr(ty, "/comments") || strstr(ty, "threadedComment"))) b->lost |= SL_NOTES;
        if (ty && strstr(ty, "/pivotTable")) b->lost |= SL_PIVOT;
    }
    const char *id = xa(xk(r, "drawing"), "r:id"), *dp = id ? rel_of(rels, id, "xl/worksheets") : NULL;
    if (dp) {
        bk_touch(b);
        xl_drawing(x, sh, dp);
    }
    xml_free(rels);
    xml_free(q);
}

static int xlsx_load(struct book *b, struct zipf *z, char *err, int en) {
    struct xl x = { .z = z, .b = b };
    struct xml *wb = zip_xml(z, "xl/workbook.xml"), *rels = zip_xml(z, "xl/_rels/workbook.xml.rels");
    struct xn *root = wb ? xk(wb->root, "workbook") : NULL;
    if (!root || !xk(root, "sheets/sheet")) {
        snprintf(err, en,
            wb ? "The file is damaged."
                : zip_name(z, 0) ? "There is no spreadsheet in this file."
                                 : "The file is damaged.");
        xml_free(wb);
        xml_free(rels);
        return -1;
    }
    xl_theme(&x);
    xl_styles(&x);
    const char *d4 = xa(xk(root, "workbookPr"), "date1904");
    x.y1904 = d4 && (*d4 == '1' || *d4 == 't');
    struct xml *ss = zip_xml(z, "xl/sharedStrings.xml");
    int cap = 0;
    for (struct xn *s = ss ? xk(ss->root, "sst/si") : NULL; s; s = xnext(s)) {
        struct str o = { 0 };
        for (struct xn *k = s->kid; k; k = k->next)
            if (k->name) {
                if (!strcmp(k->name, "t")) xtext(k, &o);
                else if (!strcmp(k->name, "r")) xtext(xk(k, "t"), &o);
            }
        if (x.nsst == cap) x.sst = realloc(x.sst, (cap = cap * 2 + 64) * sizeof(char *));
        x.sst[x.nsst++] = o.b ? o.b : strdup("");
    }
    xml_free(ss);
    int n = 0;
    for (struct xn *s = xk(root, "sheets/sheet"); s && n < 250; s = xnext(s)) {
        const char *nm = xa(s, "name"), *st = xa(s, "state");
        char safe_name[64];
        snprintf(safe_name, sizeof(safe_name), "%s", nm && *nm ? nm : "Sheet");
        if (n) ws_new(b, safe_name, n);
        else snprintf(b->s[0]->name, 64, "%s", safe_name);
        b->s[n]->hidden = st && strcmp(st, "visible");
        n++;
    }
    int i = 0;
    for (struct xn *s = xk(root, "sheets/sheet"); s && i < n; s = xnext(s), i++) {
        const char *p = rel_of(rels, xa(s, "r:id"), "xl");
        char part[512];
        snprintf(part, sizeof(part), "%s", p ? p : sfmt("xl/worksheets/sheet%d.xml", i + 1));
        if (strstr(part, "chartsheet")) b->lost |= SL_CHARTS;
        else xl_sheet(&x, i, part);
    }
    for (struct xn *k = xk(root, "definedNames/definedName"); k; k = xnext(k)) {
        const char *nm = xa(k, "name");
        if (!nm || !strncmp(nm, "_xlnm", 5) || b->nnm > 2000) continue;
        struct str o = { 0 };
        xtext(k, &o);
        if (o.n) {
            char *p = plain_src(o.b);
            if (known(p)) bk_name(b, nm, p);
            free(p);
        }
        free(o.b);
    }
    bk_touch(b);
    i = 0;
    for (struct xn *s = xk(root, "sheets/sheet"); s && i < n; s = xnext(s), i++) {
        const char *p = rel_of(rels, xa(s, "r:id"), "xl");
        if (!p) continue;
        size_t m;
        char *t = zip_get(z, p, &m);
        char *f = t ? strstr(t, "autoFilter") : NULL;
        if (f) {
            while (f > t && *f != '<') f--;
            char *e = strstr(f, "/autoFilter>"), *g = strstr(f, "/>"), *h = strchr(f, '>');
            if (h && h[-1] == '/') e = h + 1;
            else e = e ? e + 12 : g ? g + 2 : NULL;
            if (e) {
                struct xml *q = xml_parse(f, e - f);
                if (q) xl_filter(b, i, xk(q->root, "autoFilter"));
                xml_free(q);
            }
        }
        free(t);
    }
    b->cur = CLAMP(xint(xk(root, "bookViews/workbookView"), "activeTab", 0), 0, n - 1);
    if (b->s[b->cur]->hidden)
        for (i = 0; i < n; i++)
            if (!b->s[i]->hidden) {
                b->cur = i;
                break;
            }
    b->s[b->cur]->hidden = false;
    const char *name;
    for (i = 0; (name = zip_name(z, i)); i++)
        if (strstr(name, "vbaProject")) b->lost |= SL_MACROS;
    for (i = 0; i < x.nsst; i++) free(x.sst[i]);
    free(x.sst);
    free(x.xf);
    free(x.dxf);
    xml_free(wb);
    xml_free(rels);
    return 0;
}

// ---- xlsx: writing ------------------------------------------------------------------------------
// texts, each one once
struct set {
    char **s;
    int n, cap, *hash, nh;
};

static int set_add(struct set *q, const char *s) {
    if ((q->n + 1) * 2 > q->nh) {
        q->nh = MAX(64, q->nh * 2);
        q->hash = realloc(q->hash, q->nh * sizeof(int));
        memset(q->hash, 0, q->nh * sizeof(int));
        for (int i = 0; i < q->n; i++) {
            u32 h = 2166136261u;
            for (const char *p = q->s[i]; *p; p++) h = (h ^ (u8)*p) * 16777619u;
            h &= q->nh - 1;
            while (q->hash[h]) h = (h + 1) & (q->nh - 1);
            q->hash[h] = i + 1;
        }
    }
    u32 h = 2166136261u;
    for (const char *p = s; *p; p++) h = (h ^ (u8)*p) * 16777619u;
    h &= q->nh - 1;
    while (q->hash[h]) {
        if (!strcmp(q->s[q->hash[h] - 1], s)) return q->hash[h] - 1;
        h = (h + 1) & (q->nh - 1);
    }
    if (q->n == q->cap) q->s = realloc(q->s, (q->cap = q->cap * 2 + 32) * sizeof(char *));
    q->s[q->n] = strdup(s);
    q->hash[h] = ++q->n;
    return q->n - 1;
}

static void set_free(struct set *q) {
    for (int i = 0; i < q->n; i++) free(q->s[i]);
    free(q->s);
    free(q->hash);
}

static void part(struct zipw *z, const char *name, struct str *o) {
    zip_put(z, name, o->b, o->n, true);
    o->n = 0;
}

static void w_src(struct str *o, const char *src) {
    struct tok t;
    int at = 0, done = 0;
    for (;;) {
        at = fm_tok(src, at, &t);
        if (t.t == TK_END) break;
        if (t.t != TK_FUNC) continue;
        const struct func *f = func_find(src + t.a, t.b - t.a);
        if (!f || !func_new(f) || !strncmp(src + t.a, "_xlfn.", 6)) continue;
        esc(o, src + done, t.a - done);
        put(o, "_xlfn.", 6);
        done = t.a;
    }
    safe(o, src + done);
}

static void w_styles(struct zipw *z, struct book *b, struct set *dx) {
    struct set fo = { 0 }, fi = { 0 }, bo = { 0 };
    struct str c = { 0 }, x = { 0 };
    set_add(&fi, "<fill><patternFill patternType=\"none\"/></fill>");
    set_add(&fi, "<fill><patternFill patternType=\"gray125\"/></fill>");
    static const char *const HA[] = { "", "left", "center", "right" }, *const VA[] = { "bottom", "center", "top" },
                             *const BS[] = { "", "thin", "medium", "dashed", "double" };
    for (int i = 0; i < b->nxf; i++) {
        const struct xf *q = &b->xf[i];
        c.n = 0;
        putf(&c, "<font>%s%s%s%s<sz val=\"%g\"/>", q->fl & C_BOLD ? "<b/>" : "", q->fl & C_ITALIC ? "<i/>" : "",
            q->fl & C_STRIKE ? "<strike/>" : "", q->fl & C_UNDER ? "<u/>" : "", q->size / 2.0);
        if (q->col) putf(&c, "<color rgb=\"%s\"/>", hex(q->col));
        put(&c, "<name val=\"", -1);
        safe(&c, b->font[q->font]);
        putf(&c, "\"/><family val=\"%d\"/></font>",
            rd_family(b->font[q->font]) == 1       ? 1
                : rd_family(b->font[q->font]) == 2 ? 3
                                                   : 2);
        int f = set_add(&fo, c.b);
        int l = !q->bg
            ? 0
            : set_add(&fi,
                  sfmt(
                      "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"%s\"/><bgColor indexed=\"64\"/></patternFill></fill>",
                      hex(q->bg)));
        c.n = 0;
        put(&c, "<border>", -1);
        static const char *const S[] = { "left", "right", "top", "bottom" };
        static const u8 M[] = { BD_LEFT, BD_RIGHT, BD_TOP, BD_BOTTOM };
        for (int s = 0; s < 4; s++)
            if (q->b[M[s]])
                putf(&c, "<%s style=\"%s\"><color rgb=\"%s\"/></%s>", S[s], BS[MIN(q->b[M[s]], 4)], hex(q->bc), S[s]);
            else putf(&c, "<%s/>", S[s]);
        put(&c, "<diagonal/></border>", -1);
        int d = set_add(&bo, c.b);
        putf(&x, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\" xfId=\"0\"%s%s%s%s",
            q->fmt ? 163 + q->fmt : 0, f, l, d, q->fmt ? " applyNumberFormat=\"1\"" : "", f ? " applyFont=\"1\"" : "",
            l ? " applyFill=\"1\"" : "", d ? " applyBorder=\"1\"" : "");
        if (q->align || q->valign || q->wrap || q->indent) {
            put(&x, " applyAlignment=\"1\"><alignment", -1);
            if (q->align || q->indent) putf(&x, " horizontal=\"%s\"", HA[q->align ? q->align & 3 : 1]);
            if (q->valign) putf(&x, " vertical=\"%s\"", VA[MIN(q->valign, 2)]);
            if (q->wrap) put(&x, " wrapText=\"1\"", -1);
            if (q->indent) putf(&x, " indent=\"%d\"", q->indent);
            put(&x, "/></xf>", -1);
        } else put(&x, "/>", -1);
    }
    c.n = 0;
    put(&c, HEAD "<styleSheet xmlns=\"" NS_MAIN "\">", -1);
    if (b->nfmt > 1) {
        putf(&c, "<numFmts count=\"%d\">", b->nfmt - 1);
        for (int i = 1; i < b->nfmt; i++) {
            putf(&c, "<numFmt numFmtId=\"%d\" formatCode=\"", 163 + i);
            safe(&c, b->fmt[i]);
            put(&c, "\"/>", -1);
        }
        put(&c, "</numFmts>", -1);
    }
#define ALL(tag, q)                                        \
    putf(&c, "<" tag " count=\"%d\">", (q).n);             \
    for (int i = 0; i < (q).n; i++) put(&c, (q).s[i], -1); \
    put(&c, "</" tag ">", -1)
    ALL("fonts", fo);
    ALL("fills", fi);
    ALL("borders", bo);
    put(&c, "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>",
        -1);
    putf(&c, "<cellXfs count=\"%d\">", b->nxf);
    put(&c, x.b, x.n);
    put(&c, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>",
        -1);
    ALL("dxfs", *dx);
    put(&c, "</styleSheet>", -1);
#undef ALL
    part(z, "xl/styles.xml", &c);
    set_free(&fo);
    set_free(&fi);
    set_free(&bo);
    free(c.b);
    free(x.b);
}

static void w_ref(struct str *o, struct book *b, int sh, struct area g) {
    struct str t = { 0 };
    put_sheet(&t, b->s[sh]->name);
    char a[8], e[8];
    col_name(a, g.c0);
    col_name(e, g.c1);
    putf(&t, "$%s$%d", a, g.r0 + 1);
    if (g.r0 != g.r1 || g.c0 != g.c1) putf(&t, ":$%s$%d", e, g.r1 + 1);
    safe(o, t.b);
    free(t.b);
}

static void w_title(struct str *o, const char *s, bool big) {
    if (!*s) return;
    put(o, "<c:title><c:tx><c:rich><a:bodyPr/><a:p><a:pPr><a:defRPr", -1);
    putf(o, " sz=\"%d\" b=\"%d\"/></a:pPr><a:r><a:rPr lang=\"en-US\" sz=\"%d\" b=\"%d\"/><a:t>", big ? 1300 : 900, big,
        big ? 1300 : 900, big);
    safe(o, s);
    put(o, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>", -1);
}

// the values again, for programs that do not open the workbook
static void w_cache(struct str *o, struct book *b, int sh, struct area g, bool num) {
    int n = MIN((long)(g.r1 - g.r0 + 1) * (g.c1 - g.c0 + 1), 4000), i = 0;
    putf(o,
        num ? "<c:numCache><c:formatCode>General</c:formatCode><c:ptCount val=\"%d\"/>"
            : "<c:strCache><c:ptCount val=\"%d\"/>",
        n);
    for (int r = g.r0; r <= g.r1; r++)
        for (int c = g.c0; c <= g.c1; c++) {
            if (i >= n) break;
            struct val v = bk_val(b, sh, r, c);
            if (num ? v.t == V_NUM : v.t != V_NONE) {
                putf(o, "<c:pt idx=\"%d\"><c:v>", i);
                if (num) put(o, num_str(v.n), -1);
                else {
                    char t[300];
                    cell_text(b, sh, r, c, t, sizeof(t), NULL, &v);
                    safe(o, t);
                }
                put(o, "</c:v></c:pt>", -1);
            }
            i++;
        }
    put(o, num ? "</c:numCache>" : "</c:strCache>", -1);
}

void chart_xml(struct str *out, struct book *b, const struct chart *k, color ink, const char *tail) {
    struct str c = { 0 };
    const color *pal = k->own[0] ? k->own : chart_colors[k->palette];
    put(&c,
        HEAD
        "<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"" NS_REL
        "\"><c:roundedCorners val=\"0\"/><c:chart>",
        -1);
    w_title(&c, k->title, true);
    putf(&c, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/>", !*k->title);
    static const char *const TAG[] = { "barChart", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart",
        "scatterChart" };
    int kd = k->kind;
    const char *tag = TAG[kd];
    bool rounds = kd == CH_PIE || kd == CH_DONUT, scat = kd == CH_SCATTER, bars = kd <= CH_BAR;
    putf(&c, "<c:%s>", tag);
    if (bars) putf(&c, "<c:barDir val=\"%s\"/>", kd == CH_BAR ? "bar" : "col");
    if (scat) put(&c, "<c:scatterStyle val=\"lineMarker\"/>", -1);
    else if (!rounds)
        putf(&c, "<c:grouping val=\"%s\"/>", k->stacked && kd != CH_LINE ? "stacked" : bars ? "clustered" : "standard");
    putf(&c, "<c:varyColors val=\"%d\"/>", rounds);
    struct area g = area_clip(b->s[k->sh], k->data);
    int r0 = g.r0 + k->head_row, c0 = g.c0 + k->head_col;
    bool turn = k->by_row;
    int ns = turn ? g.r1 - r0 + 1 : g.c1 - c0 + 1, np = turn ? g.c1 - c0 + 1 : g.r1 - r0 + 1;
    bool xcol = scat && !(turn ? k->head_row : k->head_col) && ns > 1;
    ns = MIN(ns, 200);
    if (rounds) ns = MIN(ns, 1);
    for (int s = xcol; s < ns; s++) {
        color q = pal[(s - xcol) % 8];
        struct area v = turn ? (struct area){ r0 + s, c0, r0 + s, g.c1 } : (struct area){ r0, c0 + s, g.r1, c0 + s },
                    nm = turn ? (struct area){ r0 + s, g.c0, r0 + s, g.c0 }
                              : (struct area){ g.r0, c0 + s, g.r0, c0 + s },
                    cat = turn ? (struct area){ g.r0, c0, g.r0, g.c1 } : (struct area){ r0, g.c0, g.r1, g.c0 };
        bool names = turn ? k->head_col : k->head_row, cats = turn ? k->head_row : k->head_col;
        if (xcol) {
            cats = true;
            cat = turn ? (struct area){ r0, c0, r0, g.c1 } : (struct area){ r0, c0, g.r1, c0 };
        }
        putf(&c, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", s - xcol, s - xcol);
        if (names) {
            put(&c, "<c:tx><c:strRef><c:f>", -1);
            w_ref(&c, b, k->sh, nm);
            put(&c, "</c:f>", -1);
            w_cache(&c, b, k->sh, nm, false);
            put(&c, "</c:strRef></c:tx>", -1);
        }
        if (scat) put(&c, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>", -1);
        else if (kd == CH_LINE)
            putf(&c,
                "<c:spPr><a:ln w=\"25400\" cap=\"rnd\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill><a:round/></a:ln></c:spPr>",
                q & 0xFFFFFF);
        else if (!rounds)
            putf(&c, "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></c:spPr>", q & 0xFFFFFF);
        if (bars) put(&c, "<c:invertIfNegative val=\"0\"/>", -1);
        if (kd == CH_LINE || scat)
            putf(&c,
                "<c:marker><c:symbol val=\"circle\"/><c:size val=\"6\"/><c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill><a:ln><a:noFill/></a:ln></c:spPr></c:marker>",
                q & 0xFFFFFF);
        if (rounds)
            for (int p = 0; p < MIN(np, 60); p++)
                putf(&c,
                    "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/><c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill><a:ln w=\"19050\"><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill></a:ln></c:spPr></c:dPt>",
                    p, pal[p % 8] & 0xFFFFFF);
        if (k->labels)
            putf(&c,
                "<c:dLbls><c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>",
                !rounds, rounds);
        const char *cn = scat ? "xVal" : "cat", *vn = scat ? "yVal" : "val";
        if (cats) {
            bool num = scat;
            putf(&c, "<c:%s><c:%s><c:f>", cn, num ? "numRef" : "strRef");
            w_ref(&c, b, k->sh, cat);
            put(&c, "</c:f>", -1);
            w_cache(&c, b, k->sh, cat, num);
            putf(&c, "</c:%s></c:%s>", num ? "numRef" : "strRef", cn);
        }
        putf(&c, "<c:%s><c:numRef><c:f>", vn);
        w_ref(&c, b, k->sh, v);
        put(&c, "</c:f>", -1);
        w_cache(&c, b, k->sh, v, true);
        putf(&c, "</c:numRef></c:%s>", vn);
        if (kd == CH_LINE || scat) putf(&c, "<c:smooth val=\"%d\"/>", k->smooth);
        put(&c, "</c:ser>", -1);
    }
    if (bars) putf(&c, "<c:gapWidth val=\"80\"/>%s", k->stacked ? "<c:overlap val=\"100\"/>" : "");
    if (kd == CH_LINE) put(&c, "<c:marker val=\"1\"/>", -1);
    if (rounds) put(&c, "<c:firstSliceAng val=\"0\"/>", -1);
    if (kd == CH_DONUT) put(&c, "<c:holeSize val=\"60\"/>", -1);
    if (!rounds) put(&c, "<c:axId val=\"111\"/><c:axId val=\"222\"/>", -1);
    putf(&c, "</c:%s>", tag);
#define LINES \
    "<c:majorGridlines><c:spPr><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines>"
#define AXLN "<c:spPr><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"C8C8C8\"/></a:solidFill></a:ln></c:spPr>"
    if (!rounds) {
        putf(&c,
            "<c:%s><c:axId val=\"111\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>",
            scat ? "valAx" : "catAx", kd == CH_BAR ? "maxMin" : "minMax", kd == CH_BAR ? "l" : "b");
        w_title(&c, k->xt, false);
        putf(&c,
            "<c:numFmt formatCode=\"General\" sourceLinked=\"1\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"low\"/>" AXLN
            "<c:crossAx val=\"222\"/><c:crosses val=\"autoZero\"/></c:%s>",
            scat ? "valAx" : "catAx");
        putf(&c,
            "<c:valAx><c:axId val=\"222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>" LINES,
            kd == CH_BAR ? "b" : "l",
            (ink ? mix(luma(ink) < 0.5f ? RGB(0xFFFFFF) : RGB(0), ink, 0.25f) : RGB(0xE6E6E6)) & 0xFFFFFF);
        w_title(&c, k->yt, false);
        putf(&c,
            "<c:numFmt formatCode=\"General\" sourceLinked=\"1\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/><c:spPr><a:ln><a:noFill/></a:ln></c:spPr><c:crossAx val=\"111\"/><c:crosses val=\"%s\"/></c:valAx>",
            kd == CH_BAR ? "max" : "autoZero");
    }
    put(&c, "</c:plotArea>", -1);
    if (k->legend) put(&c, "<c:legend><c:legendPos val=\"t\"/><c:overlay val=\"0\"/></c:legend>", -1);
    put(&c, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>", -1);
    if (ink)
        putf(&c,
            "<c:spPr><a:noFill/><a:ln><a:noFill/></a:ln></c:spPr><c:txPr><a:bodyPr/><a:p><a:pPr><a:defRPr sz=\"1400\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>",
            ink & 0xFFFFFF);
    else
        put(&c,
            "<c:spPr><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill><a:ln w=\"6350\"><a:solidFill><a:srgbClr val=\"D8DCE2\"/></a:solidFill></a:ln></c:spPr>",
            -1);
    if (tail) put(&c, tail, -1);
    put(&c, "</c:chartSpace>", -1);
    *out = c;
}

static void w_chart(struct zipw *z, struct book *b, const struct chart *k, int id) {
    struct str c;
    chart_xml(&c, b, k, 0, NULL);
    part(z, sfmt("xl/charts/chart%d.xml", id), &c);
    free(c.b);
}

static int w_dxf(struct set *dx, color col, color bg) {
    struct str o = { 0 };
    put(&o, "<dxf>", -1);
    if (col) putf(&o, "<font><color rgb=\"%s\"/></font>", hex(col));
    if (bg)
        putf(&o,
            "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"%s\"/><bgColor rgb=\"%s\"/></patternFill></fill>",
            hex(bg), hex(bg));
    put(&o, "</dxf>", -1);
    int i = set_add(dx, o.b);
    free(o.b);
    return i;
}

static void w_sheet(
    struct zipw *z, struct book *b, int sh, struct set *ss, struct set *dx, int *nchart, struct str *types) {
    const struct ws *w = b->s[sh];
    struct str c = { 0 };
    char t[1024];
    put(&c, HEAD "<worksheet xmlns=\"" NS_MAIN "\" xmlns:r=\"" NS_REL "\">", -1);
    if (w->tab || w->nflt) {
        put(&c, "<sheetPr", -1);
        if (w->nflt) put(&c, " filterMode=\"1\"", -1);
        put(&c, ">", 1);
        if (w->tab) putf(&c, "<tabColor rgb=\"%s\"/>", hex(w->tab));
        put(&c, "</sheetPr>", -1);
    }
    struct area u = area_used(w);
    putf(&c, "<dimension ref=\"%s\"/>", u.r1 < 0 ? "A1" : area_name(u));
    putf(&c, "<sheetViews><sheetView%s%s zoomScale=\"%d\" workbookViewId=\"0\">",
        w->nolines ? " showGridLines=\"0\"" : "", sh == b->cur ? " tabSelected=\"1\"" : "",
        (int)(w->zoom * 100 + 0.5f));
    struct area cur = { w->cr, w->cc, w->cr, w->cc };
    if (w->fr || w->fc) {
        const char *pn = w->fr && w->fc ? "bottomRight" : w->fr ? "bottomLeft" : "topRight";
        put(&c, "<pane", -1);
        if (w->fc) putf(&c, " xSplit=\"%d\"", w->fc);
        if (w->fr) putf(&c, " ySplit=\"%d\"", w->fr);
        putf(&c,
            " topLeftCell=\"%s\" activePane=\"%s\" state=\"frozen\"/><selection pane=\"%s\" activeCell=\"%s\" sqref=\"%s\"/>",
            area_name((struct area){ w->fr, w->fc, w->fr, w->fc }), pn, pn, area_name(cur), area_name(cur));
    } else putf(&c, "<selection activeCell=\"%s\" sqref=\"%s\"/>", area_name(cur), area_name(cur));
    putf(&c,
        "</sheetView></sheetViews><sheetFormatPr defaultColWidth=\"%.6g\" defaultRowHeight=\"%.6g\" customHeight=\"1\"/>",
        w->dw / 5.25, w->dh);
    bool any = false;
    for (int i = 0; i < w->ncol;) {
        int j = i;
        while (j + 1 < w->ncol && !memcmp(&w->col[j + 1].w, &w->col[i].w, sizeof(float)) &&
            w->col[j + 1].xf == w->col[i].xf && w->col[j + 1].hidden == w->col[i].hidden)
            j++;
        const struct wcol *q = &w->col[i];
        if (q->w || q->xf || q->hidden) {
            if (!any) put(&c, "<cols>", -1);
            any = true;
            putf(&c, "<col min=\"%d\" max=\"%d\" width=\"%.8g\"", i + 1, j + 1, (q->w ? q->w : w->dw) / 5.25);
            if (q->xf) putf(&c, " style=\"%d\"", q->xf);
            if (q->hidden) put(&c, " hidden=\"1\"", -1);
            if (q->w) put(&c, " customWidth=\"1\"", -1);
            put(&c, "/>", -1);
        }
        i = j + 1;
    }
    if (any) put(&c, "</cols>", -1);
    put(&c, "<sheetData>", -1);
    for (int r = 0; r < w->nrow; r++) {
        const struct wrow *q = w->row[r];
        if (!q || !(q->n || q->h || q->xf || q->hidden || q->filtered)) continue;
        putf(&c, "<row r=\"%d\"", r + 1);
        if (q->xf) putf(&c, " s=\"%d\" customFormat=\"1\"", q->xf);
        if (q->h) putf(&c, " ht=\"%.6g\" customHeight=\"1\"", q->h);
        if (q->hidden || q->filtered) put(&c, " hidden=\"1\"", -1);
        if (!q->n) {
            put(&c, "/>", -1);
            continue;
        }
        put(&c, ">", 1);
        for (int i = 0; i < q->n; i++) {
            const struct wcell *k = &q->c[i];
            char cn[8];
            if (k->t == V_NONE && k->xf == (q->xf ? q->xf : k->col < w->ncol ? w->col[k->col].xf : 0)) continue;
            col_name(cn, k->col);
            putf(&c, "<c r=\"%s%d\"", cn, r + 1);
            if (k->xf) putf(&c, " s=\"%d\"", k->xf);
            struct val v = bk_val(b, sh, r, k->col);
            if (k->t == V_NONE) {
                put(&c, "/>", -1);
                continue;
            }
            if (k->t == V_FORM) {
                put(&c,
                    v.t == V_TEXT       ? " t=\"str\"><f>"
                        : v.t == V_BOOL ? " t=\"b\"><f>"
                        : v.t == V_ERR  ? " t=\"e\"><f>"
                                        : "><f>",
                    -1);
                w_src(&c, k->f->src);
                put(&c, "</f><v>", -1);
                if (v.t == V_TEXT) safe(&c, v.s);
                else if (v.t == V_ERR) put(&c, v.n == E_CIRC ? "#REF!" : err_name(v.n), -1);
                else put(&c, num_str(v.n), -1);
                put(&c, "</v></c>", -1);
            } else if (k->t == V_TEXT) putf(&c, " t=\"s\"><v>%d</v></c>", set_add(ss, k->s->s));
            else if (k->t == V_BOOL) putf(&c, " t=\"b\"><v>%d</v></c>", k->n != 0);
            else if (k->t == V_ERR) putf(&c, " t=\"e\"><v>%s</v></c>", err_name(k->n));
            else putf(&c, "><v>%s</v></c>", num_str(k->n));
        }
        put(&c, "</row>", -1);
    }
    put(&c, "</sheetData>", -1);
    if (w->filtering) {
        struct area f = w->filter;
        f.r1 = MAX(f.r0, MIN(f.r1, w->nrow - 1));
        putf(&c, "<autoFilter ref=\"%s\"", area_name(f));
        if (!w->nflt) put(&c, "/>", -1);
        else {
            put(&c, ">", 1);
            for (int i = 0; i < w->nflt; i++) {
                const struct filt *q = &w->flt[i];
                putf(&c, "<filterColumn colId=\"%d\"><filters%s>", q->col - f.c0, q->blank ? "" : " blank=\"1\"");
                struct set seen = { 0 };
                for (int r = f.r0 + 1; r <= f.r1; r++) {
                    struct val v;
                    cell_text(b, sh, r, q->col, t, sizeof(t), NULL, &v);
                    for (char *p = t; *p; p++)
                        if (*p == '\n') *p = ' ';
                    if (*t && !filter_hides(q, t)) set_add(&seen, t);
                }
                for (int j = 0; j < seen.n; j++) {
                    put(&c, "<filter val=\"", -1);
                    safe(&c, seen.s[j]);
                    put(&c, "\"/>", -1);
                }
                set_free(&seen);
                put(&c, "</filters></filterColumn>", -1);
            }
            put(&c, "</autoFilter>", -1);
        }
    }
    if (w->njoin) {
        putf(&c, "<mergeCells count=\"%d\">", w->njoin);
        for (int i = 0; i < w->njoin; i++) putf(&c, "<mergeCell ref=\"%s\"/>", area_name(w->join[i]));
        put(&c, "</mergeCells>", -1);
    }
    for (int i = 0; i < w->ncf; i++) {
        const struct cond *q = &w->cf[i];
        char ref[60];
        struct area g = q->g;
        snprintf(ref, sizeof(ref), "%s", area_name(g));
        putf(&c, "<conditionalFormatting sqref=\"%s\"><cfRule priority=\"%d\"", ref, i + 1);
        if (q->kind < CF_SCALE) putf(&c, " dxfId=\"%d\"", w_dxf(dx, q->col, q->bg));
        char first[24];
        snprintf(first, sizeof(first), "%s", area_name((struct area){ g.r0, g.c0, g.r0, g.c0 }));
        switch (q->kind) {
        case CF_GREATER:
        case CF_LESS:
            putf(&c, " type=\"cellIs\" operator=\"%s\"><formula>%s</formula>",
                q->kind == CF_GREATER ? "greaterThan" : "lessThan", num_str(q->a));
            break;
        case CF_BETWEEN:
            putf(&c, " type=\"cellIs\" operator=\"between\"><formula>%s</formula><formula>%s</formula>",
                num_str(MIN(q->a, q->b)), num_str(MAX(q->a, q->b)));
            break;
        case CF_EQUAL:
            put(&c, " type=\"cellIs\" operator=\"equal\"><formula>", -1);
            if (*q->text) {
                put(&c, "&quot;", -1);
                safe(&c, q->text);
                put(&c, "&quot;", -1);
            } else put(&c, num_str(q->a), -1);
            put(&c, "</formula>", -1);
            break;
        case CF_TEXT:
            put(&c, " type=\"containsText\" operator=\"containsText\" text=\"", -1);
            safe(&c, q->text);
            put(&c, "\"><formula>NOT(ISERROR(SEARCH(&quot;", -1);
            safe(&c, q->text);
            putf(&c, "&quot;,%s)))</formula>", first);
            break;
        case CF_DOUBLE: put(&c, " type=\"duplicateValues\">", -1); break;
        case CF_TOP: putf(&c, " type=\"top10\" rank=\"%d\">", CLAMP((int)q->a, 1, 1000)); break;
        case CF_SCALE:
            putf(&c, " type=\"colorScale\"><colorScale><cfvo type=\"min\"/><cfvo type=\"max\"/><color rgb=\"%s\"/>",
                hex(q->col));
            putf(&c, "<color rgb=\"%s\"/></colorScale>", hex(q->bg));
            break;
        case CF_BARS:
            putf(&c, " type=\"dataBar\"><dataBar><cfvo type=\"min\"/><cfvo type=\"max\"/><color rgb=\"%s\"/></dataBar>",
                hex(q->bg));
            break;
        }
        put(&c, "</cfRule></conditionalFormatting>", -1);
    }
    put(&c, "<pageMargins left=\"0.5\" right=\"0.5\" top=\"0.6\" bottom=\"0.6\" header=\"0.3\" footer=\"0.3\"/>", -1);
    int n = 0;
    for (int i = 0; i < w->nch; i++)
        if (w->ch[i]->sh >= 0) n++;
    if (n) put(&c, "<drawing r:id=\"rId1\"/>", -1);
    put(&c, "</worksheet>", -1);
    part(z, sfmt("xl/worksheets/sheet%d.xml", sh + 1), &c);
    if (!n) {
        free(c.b);
        return;
    }
    putf(&c,
        HEAD "<Relationships xmlns=\"" NS_PKG "\"><Relationship Id=\"rId1\" Type=\"" NS_REL
             "/drawing\" Target=\"../drawings/drawing%d.xml\"/></Relationships>",
        sh + 1);
    part(z, sfmt("xl/worksheets/_rels/sheet%d.xml.rels", sh + 1), &c);
    struct str r = { 0 };
    put(&r, HEAD "<Relationships xmlns=\"" NS_PKG "\">", -1);
    put(&c,
        HEAD
        "<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">",
        -1);
    pos_ready(b, sh);
    int j = 0;
    for (int i = 0; i < w->nch; i++) {
        const struct chart *k = w->ch[i];
        if (k->sh < 0) continue;
        int id = ++*nchart, r0 = row_at(k->y), c0 = col_at(k->x), r1 = row_at(k->y + k->h), c1 = col_at(k->x + k->w);
        j++;
        putf(&c,
            "<xdr:twoCellAnchor editAs=\"oneCell\"><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>%.0f</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%.0f</xdr:rowOff></xdr:from><xdr:to><xdr:col>%d</xdr:col><xdr:colOff>%.0f</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%.0f</xdr:rowOff></xdr:to>",
            c0, (k->x - col_x(c0)) * 12700, r0, (k->y - row_y(r0)) * 12700, c1, (k->x + k->w - col_x(c1)) * 12700, r1,
            (k->y + k->h - row_y(r1)) * 12700);
        putf(&c,
            "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"Chart %d\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:r=\"" NS_REL
            "\" r:id=\"rId%d\"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:twoCellAnchor>",
            j + 1, j, j);
        putf(&r, "<Relationship Id=\"rId%d\" Type=\"" NS_REL "/chart\" Target=\"../charts/chart%d.xml\"/>", j, id);
        w_chart(z, b, k, id);
        putf(types,
            "<Override PartName=\"/xl/charts/chart%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawingml.chart+xml\"/>",
            id);
    }
    put(&c, "</xdr:wsDr>", -1);
    put(&r, "</Relationships>", -1);
    part(z, sfmt("xl/drawings/drawing%d.xml", sh + 1), &c);
    part(z, sfmt("xl/drawings/_rels/drawing%d.xml.rels", sh + 1), &r);
    putf(types,
        "<Override PartName=\"/xl/drawings/drawing%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawing+xml\"/>",
        sh + 1);
    free(c.b);
    free(r.b);
}

static struct zipw *xlsx_zip(struct book *b) {
    struct zipw *z = zip_new();
    struct set ss = { 0 }, dx = { 0 };
    struct str ty = { 0 }, c = { 0 };
    int nchart = 0;
#define CT "application/vnd.openxmlformats-officedocument.spreadsheetml."
    struct str sheets = { 0 }, more = { 0 };
    struct zipw *keep = z;
    for (int i = 0; i < b->ns; i++) {
        w_sheet(keep, b, i, &ss, &dx, &nchart, &more);
        putf(&sheets, "<Override PartName=\"/xl/worksheets/sheet%d.xml\" ContentType=\"" CT "worksheet+xml\"/>", i + 1);
    }
    w_styles(z, b, &dx);
    put(&ty,
        HEAD
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"" CT
        "sheet.main+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" CT
        "styles+xml\"/><Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" CT "sharedStrings+xml\"/>",
        -1);
    put(&ty, sheets.b, sheets.n);
    if (more.n) put(&ty, more.b, more.n);
    put(&ty, "</Types>", -1);
    part(z, "[Content_Types].xml", &ty);
    put(&c,
        HEAD "<Relationships xmlns=\"" NS_PKG "\"><Relationship Id=\"rId1\" Type=\"" NS_REL
             "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>",
        -1);
    part(z, "_rels/.rels", &c);
    putf(&c, HEAD "<sst xmlns=\"" NS_MAIN "\" uniqueCount=\"%d\">", ss.n);
    for (int i = 0; i < ss.n; i++) {
        put(&c, "<si><t xml:space=\"preserve\">", -1);
        safe(&c, ss.s[i]);
        put(&c, "</t></si>", -1);
    }
    put(&c, "</sst>", -1);
    part(z, "xl/sharedStrings.xml", &c);
    putf(&c,
        HEAD "<workbook xmlns=\"" NS_MAIN "\" xmlns:r=\"" NS_REL
             "\"><bookViews><workbookView activeTab=\"%d\"/></bookViews><sheets>",
        b->cur);
    for (int i = 0; i < b->ns; i++) {
        put(&c, "<sheet name=\"", -1);
        safe(&c, b->s[i]->name);
        putf(&c, "\" sheetId=\"%d\"%s r:id=\"rId%d\"/>", i + 1, b->s[i]->hidden ? " state=\"hidden\"" : "", i + 1);
    }
    put(&c, "</sheets>", -1);
    int nf = 0;
    for (int i = 0; i < b->ns; i++) nf += b->s[i]->filtering;
    if (b->nnm || nf) {
        put(&c, "<definedNames>", -1);
        for (int i = 0; i < b->ns; i++)
            if (b->s[i]->filtering) {
                struct area f = b->s[i]->filter;
                f.r1 = MAX(f.r0, MIN(f.r1, b->s[i]->nrow - 1));
                putf(&c, "<definedName name=\"_xlnm._FilterDatabase\" localSheetId=\"%d\" hidden=\"1\">", i);
                w_ref(&c, b, i, f);
                put(&c, "</definedName>", -1);
            }
        for (int i = 0; i < b->nnm; i++) {
            put(&c, "<definedName name=\"", -1);
            safe(&c, b->nm[i].name);
            put(&c, "\">", -1);
            w_src(&c, b->nm[i].f->src);
            put(&c, "</definedName>", -1);
        }
        put(&c, "</definedNames>", -1);
    }
    put(&c, "<calcPr calcId=\"0\" fullCalcOnLoad=\"1\"/></workbook>", -1);
    part(z, "xl/workbook.xml", &c);
    put(&c, HEAD "<Relationships xmlns=\"" NS_PKG "\">", -1);
    for (int i = 0; i < b->ns; i++)
        putf(&c, "<Relationship Id=\"rId%d\" Type=\"" NS_REL "/worksheet\" Target=\"worksheets/sheet%d.xml\"/>", i + 1,
            i + 1);
    putf(&c,
        "<Relationship Id=\"rId%d\" Type=\"" NS_REL
        "/styles\" Target=\"styles.xml\"/><Relationship Id=\"rId%d\" Type=\"" NS_REL
        "/sharedStrings\" Target=\"sharedStrings.xml\"/></Relationships>",
        b->ns + 1, b->ns + 2);
    part(z, "xl/_rels/workbook.xml.rels", &c);
    free(c.b);
    free(ty.b);
    free(sheets.b);
    free(more.b);
    set_free(&ss);
    set_free(&dx);
    return z;
}

static int xlsx_save(struct book *b, const char *path) { return zip_write(xlsx_zip(b), path); }
char *book_bytes(struct book *b, size_t *n) { return zip_bytes(xlsx_zip(b), n); }

// ---- ods ----------------------------------------------------------------------------------------
static char *ods_src(const char *f) {  // of:=SUM([.A1:.B2];[$Other.C3])
    const char *p = strchr(f, '=');
    if (!p) return NULL;
    p++;
    struct str o = { 0 };
    bool q = false;
    for (; *p; p++) {
        if (*p == '"') q = !q;
        if (!q && !strncmp(p, "COM.MICROSOFT.", 14)) {
            p += 13;
            continue;
        }
        if (!q && !strncmp(p, "ORG.LIBREOFFICE.", 16)) {
            p += 15;
            continue;
        }
        if (!q && !strncmp(p, "ORG.OPENOFFICE.", 15)) {
            p += 14;
            continue;
        }
        if (q || (*p != '[' && *p != ';')) {
            put(&o, p, 1);
            continue;
        }
        if (*p == ';') {
            put(&o, ",", 1);
            continue;
        }
        const char *e = strchr(p, ']');
        if (!e) break;
        char r[300];
        int n = MIN(e - p - 1, 299);
        memcpy(r, p + 1, n);
        r[n] = 0;
        char *a = r, *colon = NULL;
        bool in = false;
        for (char *s = r; *s; s++) {
            if (*s == '\'') in = !in;
            if (*s == ':' && !in) {
                colon = s;
                break;
            }
        }
        if (colon) *colon = 0;
        char *dot = strrchr(a, '.');
        if (!dot) {
            put(&o, "#REF!", 5);
            p = e;
            continue;
        }
        *dot = 0;
        if (*a == '$') a++;
        if (*a) {
            put(&o, a, -1);
            put(&o, "!", 1);
        }
        put(&o, dot + 1, -1);
        if (colon) {
            char *d2 = strrchr(colon + 1, '.');
            put(&o, ":", 1);
            put(&o, d2 ? d2 + 1 : colon + 1, -1);
        }
        p = e;
    }
    if (!o.b) put(&o, "", 0);
    return o.b;
}

static __thread struct xn *ods_more;  // the styles of styles.xml

static void ods_fmt(struct xn *root, const char *name, char *o, int size) {  // <number:number-style> as "#,##0.00"
    struct str s = { 0 };
    *o = 0;
    for (int part = 0; part < 2 && !s.n && name; part++) {
        struct xn *box = xk(root, part ? "styles" : "automatic-styles");
        for (struct xn *k = box ? box->kid : NULL; k; k = k->next) {
            const char *n = k->name ? xa(k, "name") : NULL, *v;
            if (!n || strcmp(n, name) || !strstr(k->name, "-style") || !strcmp(k->name, "text-style")) continue;
            bool span = xa(k, "truncate-on-overflow") && !strcmp(xa(k, "truncate-on-overflow"), "false");
            for (struct xn *q = k->kid; q; q = q->next) {
                if (!q->name) continue;
                bool longer = (v = xa(q, "style")) && !strcmp(v, "long");
                if (!strcmp(q->name, "number") || !strcmp(q->name, "scientific-number")) {
                    bool g = (v = xa(q, "grouping")) && *v == 't';
                    int in = CLAMP(xint(q, "min-integer-digits", 1), 0, 12),
                        de = CLAMP(xint(q, "decimal-places", 0), 0, 12),
                        mi = CLAMP(xint(q, "min-decimal-places", de), 0, de),
                        ex = CLAMP(xint(q, "min-exponent-digits", 2), 1, 4);
                    if (!xa(q, "decimal-places") && !g && in <= 1 && !strcmp(q->name, "number")) {
                        put(&s, "General", -1);
                        continue;
                    }
                    if (g) {
                        put(&s, "#,", 2);
                        for (int i = 3; i > in; i--) put(&s, "#", 1);
                    }
                    if (!g && !in) put(&s, "#", 1);
                    for (int i = in; i > 0; i--) put(&s, "0", 1);
                    if (de) put(&s, ".", 1);
                    for (int i = 0; i < de; i++) put(&s, i < mi ? "0" : "#", 1);
                    if (*q->name == 's') {
                        put(&s, "E+", 2);
                        while (ex--) put(&s, "0", 1);
                    }
                } else if (!strcmp(q->name, "fraction")) put(&s, "# ?\?/?\?", -1);
                else if (!strcmp(q->name, "text") || !strcmp(q->name, "currency-symbol")) {
                    struct str t = { 0 };
                    xtext(q, &t);
                    if (t.n) {
                        bool bare = strspn(t.b, " -/:.,%()") == strlen(t.b);
                        if (!bare) put(&s, "\"", 1);
                        for (char *c = t.b; *c; c++)
                            if (*c != '"') put(&s, c, 1);
                        if (!bare) put(&s, "\"", 1);
                    }
                    free(t.b);
                } else if (!strcmp(q->name, "day")) put(&s, longer ? "dd" : "d", -1);
                else if (!strcmp(q->name, "month"))
                    put(&s, (v = xa(q, "textual")) && *v == 't' ? longer ? "mmmm" : "mmm" : longer ? "mm" : "m", -1);
                else if (!strcmp(q->name, "year")) put(&s, longer ? "yyyy" : "yy", -1);
                else if (!strcmp(q->name, "day-of-week")) put(&s, longer ? "dddd" : "ddd", -1);
                else if (!strcmp(q->name, "hours")) put(&s, span ? "[h]" : longer ? "hh" : "h", -1);
                else if (!strcmp(q->name, "minutes")) put(&s, longer ? "mm" : "m", -1);
                else if (!strcmp(q->name, "seconds")) put(&s, longer ? "ss" : "s", -1);
                else if (!strcmp(q->name, "am-pm")) put(&s, "AM/PM", -1);
                else if (!strcmp(q->name, "text-content")) put(&s, "@", 1);
            }
            break;
        }
    }
    if (s.n && strcmp(s.b, "General") && strlen(s.b) < size) snprintf(o, size, "%s", s.b);
    free(s.b);
}

static void ods_style(struct book *b, struct xn *r, const char *name, struct xf *o, int deep) {
    if (!name || deep > 8) return;
    for (int part = 0; part < 2; part++)
        for (struct xn *s = xk(r, part ? "styles/style" : "automatic-styles/style"); s; s = xnext(s)) {
            const char *n = xa(s, "name"), *fam = xa(s, "family");
            if (!n || strcmp(n, name) || (fam && strcmp(fam, "table-cell"))) continue;
            ods_style(b, r, xa(s, "parent-style-name"), o, deep + 1);
            if (xa(s, "data-style-name")) {
                char code[120];
                ods_fmt(r, xa(s, "data-style-name"), code, sizeof(code));
                if (!*code && ods_more) ods_fmt(ods_more, xa(s, "data-style-name"), code, sizeof(code));
                if (*code) o->fmt = fmt_id(b, code);
            }
            struct xn *c = xk(s, "table-cell-properties"), *t = xk(s, "text-properties"),
                      *p = xk(s, "paragraph-properties");
            const char *v;
            if ((v = xa(c, "background-color")) && *v == '#') o->bg = RGB(strtoul(v + 1, NULL, 16));
            static const char *const S[] = { "border-top", "border-right", "border-bottom", "border-left" };
            for (int i = 0; i < 4; i++) {
                v = xa(c, S[i]);
                if (!v) v = xa(c, "border");
                if (v && strcmp(v, "none")) {
                    o->b[i] = strstr(v, "double")               ? 4
                        : strstr(v, "dash") || strstr(v, "dot") ? 3
                        : atof(v) >= 1.4                        ? 2
                                                                : 1;
                    const char *h = strchr(v, '#');
                    if (h) o->bc = RGB(strtoul(h + 1, NULL, 16));
                }
            }
            if ((v = xa(c, "wrap-option"))) o->wrap = !strcmp(v, "wrap");
            if ((v = xa(c, "vertical-align")))
                o->valign = !strcmp(v, "top") ? CV_TOP : !strcmp(v, "middle") ? CV_MIDDLE : CV_BOTTOM;
            if ((v = xa(t, "font-weight"))) o->fl = (o->fl & ~C_BOLD) | (strcmp(v, "normal") ? C_BOLD : 0);
            if ((v = xa(t, "font-style"))) o->fl = (o->fl & ~C_ITALIC) | (strcmp(v, "normal") ? C_ITALIC : 0);
            if ((v = xa(t, "text-underline-style")) && strcmp(v, "none")) o->fl |= C_UNDER;
            if ((v = xa(t, "color")) && *v == '#') {
                o->col = RGB(strtoul(v + 1, NULL, 16));
                if (!(o->col & 0xFFFFFF)) o->col = 0;
            }
            if ((v = xa(t, "font-size")) && atof(v) > 0) o->size = CLAMP((int)(atof(v) * 2 + 0.5), 2, 250);
            if ((v = xa(t, "font-name"))) o->font = bk_font(b, v);
            if ((v = xa(p, "text-align")))
                o->align = !strcmp(v, "center")                ? CA_CENTER
                    : !strcmp(v, "end") || !strcmp(v, "right") ? CA_RIGHT
                                                               : CA_LEFT;
            return;
        }
}

static int ods_load(struct book *b, struct zipf *z, const char *text, char *err, int en) {
    struct xml *x = xml_parse(text, strlen(text)), *st = zip_xml(z, "styles.xml");
    struct xn *r = x ? xk(x->root, "document-content") : NULL, *s = xk(r, "body/spreadsheet");
    if (!s) {
        snprintf(err, en, "There is no spreadsheet in this file.");
        xml_free(x);
        xml_free(st);
        return -1;
    }
    ods_more = st ? xk(st->root, "document-styles") : NULL;
    int n = 0;
    struct {
        const char *n;
        int id;
    } seen[256];
    int ns = 0;
    for (struct xn *t = xk(s, "table"); t && n < 250; t = xnext(t)) {
        const char *nm = xa(t, "name");
        if (n) ws_new(b, nm, n);
        else if (nm) snprintf(b->s[0]->name, 64, "%s", nm);
        n++;
    }
    n = 0;
    for (struct xn *t = xk(s, "table"); t && n < 250; t = xnext(t), n++) {
        struct ws *w = b->s[n];
        w->dw = 64;
        int c = 0;
        for (struct xn *k = xk(t, "table-column"); k && c < 400; k = xnext(k)) {
            int rep = CLAMP(xint(k, "number-columns-repeated", 1), 1, MAXCOL);
            const char *sn = xa(k, "style-name"), *cw = NULL;
            for (struct xn *q = xk(r, "automatic-styles/style"); q && sn; q = xnext(q))
                if (xa(q, "name") && !strcmp(xa(q, "name"), sn))
                    cw = xa(xk(q, "table-column-properties"), "column-width");
            double pt = cw ? atof(cw) *
                    (strstr(cw, "in")          ? 72
                            : strstr(cw, "cm") ? 28.3465
                            : strstr(cw, "mm") ? 2.83465
                                               : 1)
                           : 0;
            const char *vis = xa(k, "visibility");
            bool hid = vis && strcmp(vis, "visible");
            if ((pt > 0 || hid) && c + rep <= 400) {
                if (c + rep > w->ncol) {
                    w->col = realloc(w->col, (c + rep) * sizeof(*w->col));
                    memset(w->col + w->ncol, 0, (c + rep - w->ncol) * sizeof(*w->col));
                    w->ncol = c + rep;
                }
                for (int i = c; i < c + rep; i++) {
                    w->col[i].w = pt > 0 ? clampf(pt, 2, 1500) : 0;
                    w->col[i].hidden = hid;
                }
            }
            c += rep;
        }
        int row = 0;
        struct xn *stack[8];
        int sp = 0;
        for (struct xn *k = t->kid; k || sp; k = k ? k->next : NULL) {
            if (!k) {
                k = stack[--sp];
                continue;
            }
            if (!k->name) continue;
            if ((!strcmp(k->name, "table-header-rows") || !strcmp(k->name, "table-row-group") ||
                    !strcmp(k->name, "table-rows")) &&
                sp < 8 && k->kid) {
                stack[sp++] = k;
                k = &(struct xn){ .next = k->kid };
                continue;
            }
            if (!strcmp(k->name, "shapes")) {
                b->lost |= SL_PICTURES;
                continue;
            }
            if (strcmp(k->name, "table-row")) continue;
            int rr = CLAMP(xint(k, "number-rows-repeated", 1), 1, MAXROW);
            int col = 0;
            bool filled = false;
            for (struct xn *q = k->kid; q; q = q->next)
                if (q->name && (xa(q, "value-type") || xa(q, "formula") || xk(q, "p"))) filled = true;
            if (row >= MAXROW) break;
            {
                const char *vis = xa(k, "visibility"), *sn = xa(k, "style-name");
                double ht = 0;
                if (sn)
                    for (struct xn *q = xk(r, "automatic-styles/style"); q; q = xnext(q))
                        if (xa(q, "name") && !strcmp(xa(q, "name"), sn)) {
                            struct xn *pr = xk(q, "table-row-properties");
                            const char *o = xa(pr, "use-optimal-row-height"), *h = xa(pr, "row-height");
                            if (o && *o == 'f' && h)
                                ht = atof(h) *
                                    (strstr(h, "in")          ? 72
                                            : strstr(h, "cm") ? 28.3465
                                            : strstr(h, "mm") ? 2.83465
                                                              : 1);
                            break;
                        }
                bool hid = vis && strcmp(vis, "visible");
                if ((hid || ht > 0) && rr < 5000)
                    for (int i = 0; i < rr && row + i < MAXROW; i++) {
                        struct wrow *o = own_row(w, row + i);
                        o->hidden = hid;
                        if (ht > 0) o->h = MIN(ht, 800);
                    }
            }
            for (struct xn *q = k->kid; q && col < MAXCOL; q = q->next) {
                if (!q->name || (strcmp(q->name, "table-cell") && strcmp(q->name, "covered-table-cell"))) continue;
                int rep = CLAMP(xint(q, "number-columns-repeated", 1), 1, MAXCOL - col);
                const char *vt = xa(q, "value-type"), *f = xa(q, "formula"), *sn = xa(q, "style-name");
                struct xf o = b->xf[0];
                int id = 0;
                if (sn) {
                    int i = 0;
                    while (i < ns && strcmp(seen[i].n, sn)) i++;
                    if (i == ns) {
                        ods_style(b, r, sn, &o, 0);
                        if (st) {
                            struct xn *sr = xk(st->root, "document-styles");
                            struct xf d = b->xf[0];
                            ods_style(b, sr, sn, &d, 0);
                            if (!memcmp(&o, &b->xf[0], sizeof(o))) o = d;
                        }
                        id = xf_id(b, o);
                        if (ns < 256) {
                            seen[ns].n = sn;
                            seen[ns++].id = id;
                        }
                    } else id = seen[i].id;
                    o = b->xf[id];
                }
                struct val v = { 0 };
                struct str tx = { 0 };
                if (vt) {
                    if (!strcmp(vt, "string")) {
                        for (struct xn *p = xk(q, "p"); p; p = xnext(p)) {
                            if (tx.n) put(&tx, "\n", 1);
                            xtext(p, &tx);
                        }
                        v.t = V_TEXT;
                        v.s = tx.b ? tx.b : "";
                    } else if (!strcmp(vt, "boolean")) {
                        v.t = V_BOOL;
                        v.n = xa(q, "boolean-value") && *xa(q, "boolean-value") == 't';
                    } else if (!strcmp(vt, "date")) {
                        const char *d = xa(q, "date-value"), *fm = NULL;
                        v = typed(d ? d : "", &fm);
                        if (v.t != V_NUM) v.t = V_NONE;
                        if (!o.fmt) o.fmt = fmt_id(b, fm);
                    } else if (!strcmp(vt, "time")) {
                        const char *d = xa(q, "time-value");
                        int h = 0, m = 0;
                        float sc = 0;
                        if (d) sscanf(d, "PT%dH%dM%fS", &h, &m, &sc);
                        v.t = V_NUM;
                        v.n = (h * 3600.0 + m * 60 + sc) / 86400;
                        if (!o.fmt) o.fmt = fmt_id(b, h > 23 ? "[h]:mm:ss" : "h:mm");
                    } else {
                        v.t = V_NUM;
                        v.n = xnum(q, "value", 0);
                        if (!strcmp(vt, "percentage") && !o.fmt) o.fmt = fmt_id(b, "0.00%");
                        if (!strcmp(vt, "currency") && !o.fmt) {
                            const char *cu = xa(q, "currency");
                            o.fmt = fmt_id(b,
                                cu && !strcmp(cu, "EUR")       ? "#,##0.00 \"€\""
                                    : cu && !strcmp(cu, "USD") ? "\"$\"#,##0.00"
                                    : cu && !strcmp(cu, "GBP") ? "\"£\"#,##0.00"
                                    : cu && !strcmp(cu, "INR") ? "\"₹\"#,##0.00"
                                                               : "#,##0.00");
                        }
                    }
                    id = xf_id(b, o);
                }
                if (xk(q, "annotation")) b->lost |= SL_NOTES;
                char *src = f ? ods_src(f) : NULL;
                bool fok = src && known(src);
                if (src && !fok) b->lost |= SL_FORMULAS;
                int nr = filled ? MIN(rr, 2000) : 0;
                if (!filled && id && rr < 200) nr = rr;
                if (strcmp(q->name, "covered-table-cell") && (v.t || fok || (id && rep < 100)))
                    for (int i = 0; i < nr && row + i < MAXROW; i++)
                        for (int j = 0; j < MIN(rep, 1000); j++) {
                            if (fok) cell_formula(w, row + i, col + j, src);
                            else if (v.t) cell_set(w, row + i, col + j, v);
                            if (id || v.t || fok) cell_own(w, row + i, col + j)->xf = id;
                        }
                int cs = xint(q, "number-columns-spanned", 1), rs = xint(q, "number-rows-spanned", 1);
                if ((cs > 1 || rs > 1) && cs > 0 && rs > 0 && cs <= MAXCOL - col && rs <= MAXROW - row)
                    area_join(b, n, (struct area){ row, col, row + rs - 1, col + cs - 1 }, true);
                free(src);
                free(tx.b);
                col += rep;
            }
            row = MIN(MAXROW, row + rr);
        }
    }
    for (struct xn *k = xk(s, "named-expressions/named-range"); k; k = xnext(k)) {
        const char *nm = xa(k, "name"), *rg = xa(k, "cell-range-address");
        if (!nm || !rg || b->nnm > 2000) continue;
        struct str t = { 0 };
        putf(&t, "=[%s]", rg);
        char *q = ods_src(t.b);
        if (q && known(q)) bk_name(b, nm, q);
        free(q);
        free(t.b);
    }
    for (struct xn *k = xk(s, "named-expressions/named-expression"); k; k = xnext(k)) {
        const char *nm = xa(k, "name"), *f = xa(k, "expression");
        if (!nm || !f || b->nnm > 2000) continue;
        struct str t = { 0 };
        putf(&t, "=%.3000s", f);
        char *q = ods_src(t.b);
        if (q && known(q)) bk_name(b, nm, q);
        free(q);
        free(t.b);
    }
    ods_more = NULL;
    bk_touch(b);
    xml_free(x);
    xml_free(st);
    return 0;
}

// ---- csv ----------------------------------------------------------------------------------------
int csv_read(struct book *b, int sh, int r0, int c0, const char *s, size_t n, char sep, struct area *g) {
    const char *e = s + n;
    if (n > 5 && !strncasecmp(s, "sep=", 4)) {
        sep = s[4];
        s = memchr(s, '\n', n);
        s = s ? s + 1 : e;
    }
    if (!sep) {
        static const char C[] = "\t;,|";
        int best = 0;
        sep = ',';
        for (int k = 0; k < 4; k++) {
            int lines = 0, same = 0, want = -1, now = 0;
            bool q = false;
            for (const char *p = s; p < e && lines < 30; p++) {
                if (*p == '"') q = !q;
                else if (!q && *p == C[k]) now++;
                else if (!q && *p == '\n') {
                    if (want < 0) want = now;
                    same += now == want && now;
                    lines++;
                    now = 0;
                }
            }
            if (want < 0 && now) {
                same = 1;
                want = now;
            }
            int score = same * (want > 0 ? 10 : 0) + MIN(want, 5);
            if (score > best) {
                best = score;
                sep = C[k];
            }
        }
    }
    struct ws *w = own_ws(b, sh);
    int r = r0, c = c0, r1 = r0, c1 = c0;
    struct str f = { 0 };
    bool was = comma_decimal;
    comma_decimal = sep == ';';
    const char *p = s;
    while (p < e && r < MAXROW) {
        f.n = 0;
        bool quoted = *p == '"';
        if (quoted) {
            p++;
            while (p < e) {
                if (*p == '"') {
                    if (p + 1 < e && p[1] == '"') {
                        put(&f, "\"", 1);
                        p += 2;
                        continue;
                    }
                    p++;
                    break;
                }
                if (*p != '\r') put(&f, p, 1);
                p++;
            }
        }
        while (p < e && *p != sep && *p != '\n') {
            if (*p != '\r') put(&f, p, 1);
            p++;
        }
        if (f.n && c < MAXCOL) {
            const char *fm = NULL;
            const char *t = f.b;
            int l = strlen(t);
            struct val v = { .t = V_TEXT };
            v.s = t;
            bool zeros = t[0] == '0' && l > 1 && isdigit((u8)t[1]) && strspn(t, "0123456789") == l,
                 big = strspn(t, "0123456789") == l && l > 15;
            if (!quoted || sep == '\t' ? !zeros && !big && *t != '\'' : false) v = typed(t, &fm);
            else if (quoted && !zeros && !big) {
                struct val q = typed(t, &fm);
                if (q.t == V_NUM && strpbrk(t, ".,") && !fmt_date(fm ? fm : "")) v = q;
                else fm = NULL;
            }
            cell_set(w, r, c, v);
            if (fm) {
                struct xf x = b->xf[xf_at(w, r, c)];
                if (!x.fmt) {
                    x.fmt = fmt_id(b, fm);
                    cell_own(w, r, c)->xf = xf_id(b, x);
                }
            }
            r1 = MAX(r1, r);
            c1 = MAX(c1, c);
        }
        if (p >= e) break;
        if (*p == '\n') {
            r++;
            c = c0;
        } else c++;
        p++;
    }
    comma_decimal = was;
    free(f.b);
    if (g) *g = (struct area){ r0, c0, r1, c1 };
    bk_touch(b);
    return r1 - r0 + 1;
}

void csv_write(struct book *b, int sh, struct area g, char sep, struct str *o, bool shown) {
    char t[8192];
    for (int r = g.r0; r <= g.r1; r++) {
        for (int c = g.c0; c <= g.c1; c++) {
            if (c > g.c0) put(o, &sep, 1);
            struct val v;
            cell_text(b, sh, r, c, t, sizeof(t), NULL, &v);
            const char *s = t;
            if (!shown && v.t == V_NUM && !fmt_date(b->fmt[b->xf[xf_at(b->s[sh], r, c)].fmt])) s = num_str(v.n);
            if (v.t == V_TEXT && v.s) s = v.s;
            char bad[4] = { sep, '"', '\n', 0 };
            if (strpbrk(s, bad)) {
                put(o, "\"", 1);
                for (const char *p = s; *p; p++) {
                    if (*p == '"') put(o, "\"", 1);
                    put(o, p, 1);
                }
                put(o, "\"", 1);
            } else put(o, s, -1);
        }
        if (r < g.r1 || !shown) put(o, "\n", 1);
    }
    if (!o->b) put(o, "", 0);
}

// ---- opening, saving, printing ------------------------------------------------------------------
int book_load(struct book *b, const char *path, char *err, int en) {
    size_t n;
    char *s = read_file(path, &n);
    if (!s) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    int r = 0;
    if (n > 4 && !memcmp(s, "PK\3\4", 4)) {
        struct zipf *z = zip_open(s, n);
        if (!z) {
            snprintf(err, en, "The file is damaged.");
            r = -1;
        } else {
            char *m = zip_get(z, "content.xml", NULL);
            r = m ? ods_load(b, z, m, err, en) : xlsx_load(b, z, err, en);
            free(m);
            zip_close(z);
        }
    } else if (n > 8 && !memcmp(s, "\xD0\xCF\x11\xE0", 4)) {
        snprintf(
            err, en, "This is the old .xls format of Excel 97, or a table with a password. Save it as .xlsx first.");
        r = -1;
    } else {
        bool wide = n > 2 && ((u8)s[0] == 0xFF || (u8)s[0] == 0xFE);
        if (!wide && n && memchr(s, 0, MIN(n, 8000))) {
            snprintf(err, en, "This is not a table that Sheets can read.");
            r = -1;
        } else {
            size_t m;
            const char *cs = NULL;
            if (!wide) {
                bool ok = true;
                for (size_t i = 0; i < n && ok;) {
                    u32 cp;
                    int l = utf8_get(s + i, &cp);
                    if (l < 1) break;
                    if (l == 1 && (u8)s[i] >= 0x80) ok = false;
                    i += l;
                }
                cs = ok ? "utf-8" : "windows-1252";
            }
            char *u = to_utf8(s, n, cs, "text/csv", &m), *p = u;
            if (m > 2 && !memcmp(p, "\xEF\xBB\xBF", 3)) {
                p += 3;
                m -= 3;
            }
            char nm[60];
            snprintf(nm, sizeof(nm), "%s", base_name(path));
            char *dot = strrchr(nm, '.');
            if (dot) *dot = 0;
            for (char *q = nm; *q; q++)
                if (strchr("[]*?:/\\", *q)) *q = ' ';
            if (*nm) snprintf(b->s[0]->name, 64, "%.31s", nm);
            csv_read(b, 0, 0, 0, p, m, ext_in(path, "tsv tab") ? '\t' : 0, NULL);
            free(u);
            struct ws *w = b->s[0];
            for (int c = 0; c < MIN(w->maxc, 60); c++) {
                float tw = text_width(b, 0, c);
                if (tw > w->dw) {
                    if (c >= w->ncol) {
                        w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
                        memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
                        w->ncol = c + 1;
                    }
                    w->col[c].w = MIN(tw, 220);
                }
            }
        }
    }
    free(s);
    if (!r) {
        for (int i = 0; i < b->ns; i++)
            if (b->s[i]->maxc > MAXCOL) b->s[i]->maxc = MAXCOL;
        bk_ready(b);
    }
    return r;
}

int book_save(struct book *b, const char *path, char *err, int en) {
    int r;
    if (ext_in(path, "csv tsv tab txt")) {
        struct str o = { 0 };
        struct area g = area_used(b->s[b->cur]);
        if (g.r1 >= 0) csv_write(b, b->cur, g, ext_in(path, "csv") ? ',' : '\t', &o, false);
        r = write_file(path, o.b ? o.b : "", o.n);
        free(o.b);
    } else r = ext_in(path, "pdf") ? book_pdf(b, path) : xlsx_save(b, path);
    if (r) snprintf(err, en, "%s", strerror(errno));
    return r;
}

int book_pdf(struct book *b, const char *path) {
    struct pdf *f = pdf_new(base_name(path));
    int pages = 0;
    const float M = 36, FOOT = 18;
    for (int sh = 0; sh < b->ns; sh++) {
        const struct ws *w = b->s[sh];
        if (w->hidden) continue;
        struct area u = area_used(w);
        pos_ready(b, sh);
        for (int r = 0; r < w->nrow; r++)
            if (w->row[r])
                for (int i = 0; i < w->row[r]->n; i++) {
                    const struct xf *x = &b->xf[w->row[r]->c[i].xf];
                    if (x->bg || x->b[0] || x->b[1] || x->b[2] || x->b[3]) {
                        u.r1 = MAX(u.r1, r);
                        u.c1 = MAX(u.c1, w->row[r]->c[i].col);
                    }
                }
        for (int i = 0; i < w->nch; i++) {
            u.r1 = MAX(u.r1, row_at(w->ch[i]->y + w->ch[i]->h));
            u.c1 = MAX(u.c1, col_at(w->ch[i]->x + w->ch[i]->w));
        }
        if (u.r1 < 0) continue;
        for (int i = 0; i < w->njoin; i++)
            if (w->join[i].r0 <= u.r1 && w->join[i].c0 <= u.c1) {
                u.r1 = MAX(u.r1, w->join[i].r1);
                u.c1 = MAX(u.c1, w->join[i].c1);
            }
        double wide = col_x(u.c1 + 1), high = row_y(u.r1 + 1);
        bool land = wide > 595.3 - 2 * M && wide > high * 0.9;
        float pw = land ? 841.9 : 595.3, ph = land ? 595.3 : 841.9, aw = pw - 2 * M, ah = ph - 2 * M - FOOT,
              z = clampf(aw / MAX(wide, 1), 0.5f, 1);
        int fr = row_y(w->fr) * z < ah * 0.4 ? MIN(w->fr, u.r1 + 1) : 0,
            fc = col_x(w->fc) * z < aw * 0.4 ? MIN(w->fc, u.c1 + 1) : 0;
        double hh = row_y(fr) * z, ww = col_x(fc) * z;
        int first = pages, total = 0;
        bool mark = false;
        for (int pass = 0; pass < 2; pass++) {
            int no = 0;
            for (int c0 = fc; c0 <= MAX(u.c1, fc);) {
                int c1 = c0;
                while (c1 < u.c1 && (col_x(c1 + 2) - col_x(c0)) * z + ww <= aw + 0.5) c1++;
                for (int i = 0; i < w->nch && c1 < u.c1; i++) {
                    const struct chart *k = w->ch[i];
                    double e = col_x(c1 + 1);
                    if (k->x < e - 1 && k->x + k->w > e + 1 && k->w * z <= aw - ww && col_at(k->x) > c0) {
                        c1 = col_at(k->x) - 1;
                        i = -1;
                    }
                }
                for (int r0 = fr; r0 <= MAX(u.r1, fr);) {
                    int r1 = r0;
                    while (r1 < u.r1 && (row_y(r1 + 2) - row_y(r0)) * z + hh <= ah + 0.5) r1++;
                    for (int i = 0; i < w->nch && r1 < u.r1; i++) {
                        const struct chart *k = w->ch[i];
                        double e = row_y(r1 + 1);
                        if (k->y < e - 1 && k->y + k->h > e + 1 && k->h * z <= ah - hh && row_at(k->y) > r0) {
                            r1 = row_at(k->y) - 1;
                            i = -1;
                        }
                    }
                    no++;
                    if (pass) {
                        struct canvas *c = pdf_page(f, pw, ph);
                        pages++;
                        if (!mark) {
                            pdf_mark(f, 0, w->name, 0);
                            mark = true;
                        }
                        struct box o = c->clip;
                        double y = M + hh - row_y(r0) * z, x = M + ww - col_x(c0) * z;
                        struct {
                            struct area g;
                            double x, y;
                        } Q[4] = { { { r0, c0, r1, c1 }, x, y }, { { 0, c0, fr - 1, c1 }, x, M },
                            { { r0, 0, r1, fc - 1 }, M, y }, { { 0, 0, fr - 1, fc - 1 }, M, M } };
                        for (int i = 0; i < 4; i++) {
                            struct area g = Q[i].g;
                            if (g.r1 < g.r0 || g.c1 < g.c0) continue;
                            float X
                            = Q[i].x + col_x(g.c0) * z, Y = Q[i].y + row_y(g.r0) * z;
                            clip_to(c,
                                R(X - 1, Y - 1, (col_x(g.c1 + 1) - col_x(g.c0)) * z + 2,
                                    (row_y(g.r1 + 1) - row_y(g.r0)) * z + 2));
                            cells_draw(c, b, sh, g, Q[i].x, Q[i].y, z, CD_PAPER, -1, -1);
                            c->clip = o;
                            pos_ready(b, sh);
                        }
                        float cx = c0 == fc ? M : M + ww, cy = r0 == fr ? M : M + hh;
                        clip_to(c,
                            R(cx, cy, MIN(aw - (cx - M), x + col_x(c1 + 1) * z - cx + 1),
                                MIN(ah - (cy - M), y + row_y(r1 + 1) * z - cy + 1)));
                        for (int i = 0; i < w->nch; i++) {
                            const struct chart *k = w->ch[i];
                            struct rect q = R(x + k->x * z, y + k->y * z, k->w * z, k->h * z);
                            if (q.y > M + ah || q.y + q.h < M || q.x > M + aw || q.x + q.w < M) continue;
                            fill(c, q, RGB(0xFFFFFF));
                            chart_draw(c, b, k, q, z, false);
                            round_line(c, q, 0, 0.5f, RGB(0xD8DCE2));
                        }
                        c->clip = o;
                        pos_ready(b, sh);
                        struct rect q = R(M, ph - M - 10, pw - 2 * M, 12);
                        text_in(c, q, A_LEFT, F_REG, 8, w->name, RGB(0x8A93A3));
                        text_in(c, q, A_RIGHT, F_REG, 8, sfmt("%d / %d", pages - first, total), RGB(0x8A93A3));
                    }
                    if (no > 3000) break;
                    r0 = r1 + 1;
                }
                if (no > 3000) break;
                c0 = c1 + 1;
            }
            total = no;
        }
    }
    if (!pages) pdf_page(f, 595.3, 841.9);
    return pdf_save(f, path);
}
