// SPDX-License-Identifier: GPL-3.0-or-later
// Workbooks that call themselves .xls and are none: "XML Spreadsheet 2003", what many programs and web sites write as
// their export, and web pages with a table in them.
#include "convert.h"

static int number(const char **p) {
    int v = 0, k = 0;
    while (isdigit((u8) * *p) && k++ < 8) v = v * 10 + *(*p)++ - '0';
    return v;
}

static bool wordy(char c) { return isalnum((u8)c) || c == '_' || c == '.' || (u8)c >= 0x80; }

static bool axis(const char **p, char k, int from, int *at, bool *fix) {  // R, R5, R[-2]
    const char *s = *p;
    if (*s != k) return false;
    s++;
    *at = from, *fix = false;
    if (*s == '[') {
        s++;
        int sign = *s == '-' ? -1 : 1;
        if (*s == '-' || *s == '+') s++;
        if (!isdigit((u8)*s)) return false;
        *at = from + sign * number(&s);
        if (*s++ != ']') return false;
    } else if (isdigit((u8)*s)) *at = number(&s) - 1, *fix = true;
    *p = s;
    return true;
}

// a formula with places like R[-1]C2 as one with A1, for the cell r, c
static char *a1_src(const char *s, int r, int c) {
    struct str o = { 0 };
    put(&o, "", 0);
    char last = 0;
    bool range = false;
    while (*s) {
        if (*s == '"' || *s == '\'') {
            const char *e = s + 1;
            while (*e && (*e != *s || e[1] == *s)) e += *e == *s ? 2 : 1;
            e += *e != 0;
            put(&o, s, e - s);
            last = e[-1], s = e;
            continue;
        }
        const char *p = s;
        int rr, cc;
        bool fr = false, fc = false, row = false, col = false;
        if (!wordy(last) && last != '[') {
            row = axis(&p, 'R', r, &rr, &fr);
            const char *q = p;
            col = axis(&q, 'C', c, &cc, &fc);
            if (col) p = q;
        }
        if ((row || col) && !wordy(*p) && *p != '(' && *p != '!') {
            rr = row ? CLAMP(rr, 0, MAXROW - 1) : 0, cc = col ? CLAMP(cc, 0, MAXCOL - 1) : 0;
            char cn[12] = "";
            if (col) col_name(cn, cc);
            if (row && col) putf(&o, "%s%s%s%d", fc ? "$" : "", cn, fr ? "$" : "", rr + 1);
            else {
                char one[24];
                if (row) snprintf(one, sizeof(one), "%s%d", fr ? "$" : "", rr + 1);
                else snprintf(one, sizeof(one), "%s%s", fc ? "$" : "", cn);
                putf(&o, *p == ':' || range ? "%s" : "%s:%s", one, one);
            }
            range = *p == ':';
            last = 'A', s = p;
            continue;
        }
        if (*s != ':') range = false;
        // a whole word at once, so that nothing in the middle of it is taken for a place
        const char *e = s;
        while (wordy(*e)) e++;
        if (e == s) e++;
        put(&o, s, e - s);
        last = e[-1], s = e;
    }
    return o.b;
}

static double day_of(const char *s) {  // 2008-05-12T10:30:00.000
    int y = 0, m = 0, d = 0, hh = 0, mm = 0;
    double ss = 0;
    if (sscanf(s, "%d-%d-%dT%d:%d:%lf", &y, &m, &d, &hh, &mm, &ss) < 3) return 0;
    if (y == 1899 && m == 12 && d == 31) return (hh * 3600 + mm * 60 + ss) / 86400;
    return day_num(y, m, d) + (hh * 3600 + mm * 60 + ss) / 86400;
}

static int err_no(const char *s) {
    for (int i = E_NULL; i < E_CIRC; i++)
        if (!strcasecmp(err_name(i), s)) return i;
    return E_VALUE;
}

struct xstyle {
    const char *id;
    int xf;
    bool across;
};

static int by_id(const void *a, const void *b) {
    return strcmp(((const struct xstyle *)a)->id, ((const struct xstyle *)b)->id);
}

static const char *format_of(const char *f) {
    static const char *const F[][2] = { { "General", "" }, { "General Number", "" },
        { "General Date", "dd/mm/yyyy hh:mm" }, { "Long Date", "d mmmm yyyy" }, { "Medium Date", "d-mmm-yy" },
        { "Short Date", "dd/mm/yyyy" }, { "Long Time", "hh:mm:ss" }, { "Medium Time", "h:mm AM/PM" },
        { "Short Time", "hh:mm" }, { "Currency", "#,##0.00" }, { "Euro Currency", "€ #,##0.00" }, { "Fixed", "0.00" },
        { "Standard", "#,##0.00" }, { "Percent", "0.00%" }, { "Scientific", "0.00E+00" },
        { "Yes/No", "\"Yes\";\"Yes\";\"No\"" }, { "True/False", "\"True\";\"True\";\"False\"" },
        { "On/Off", "\"On\";\"On\";\"Off\"" } };
    for (int i = 0; i < LEN(F); i++)
        if (!strcmp(F[i][0], f)) return F[i][1];
    return f;
}

static color hex(const char *s) { return s && *s == '#' && strlen(s) == 7 ? RGB(strtoul(s + 1, NULL, 16)) : 0; }

static bool yes(const char *s) { return s && (*s == '1' || *s == 't' || *s == 'T'); }

static void look_of(struct book *b, const struct xn *k, struct xf *o, bool *across) {
    const struct xn *q = xk(k, "Alignment");
    const char *s = xa(q, "Horizontal");
    if (s)
        o->align = !strcmp(s, "Left") || !strcmp(s, "Justify") ? CA_LEFT
            : !strncmp(s, "Center", 6)                         ? CA_CENTER
            : !strcmp(s, "Right")                              ? CA_RIGHT
                                                               : CA_AUTO,
        *across = !strcmp(s, "CenterAcrossSelection");
    if ((s = xa(q, "Vertical"))) o->valign = !strcmp(s, "Top") ? CV_TOP : !strcmp(s, "Center") ? CV_MIDDLE : CV_BOTTOM;
    if ((s = xa(q, "WrapText"))) o->wrap = yes(s);
    if (xa(q, "Indent")) o->indent = CLAMP((int)xnum(q, "Indent", 0), 0, 15);
    if (xk(k, "Borders")) memset(o->b, 0, sizeof(o->b));
    for (const struct xn *l = xk(k, "Borders/Border"); l; l = xnext(l)) {
        const char *at = xa(l, "Position"), *ls = xa(l, "LineStyle");
        int side = !at              ? -1
            : !strcmp(at, "Top")    ? BD_TOP
            : !strcmp(at, "Right")  ? BD_RIGHT
            : !strcmp(at, "Bottom") ? BD_BOTTOM
            : !strcmp(at, "Left")   ? BD_LEFT
                                    : -1;
        if (side < 0 || !ls || !strcmp(ls, "None")) continue;
        o->b[side] = !strcmp(ls, "Double")             ? 4
            : strstr(ls, "Dash") || !strcmp(ls, "Dot") ? 3
            : xnum(l, "Weight", 1) >= 2                ? 2
                                                       : 1;
        color c = hex(xa(l, "Color"));
        if (c) o->bc = c;
    }
    if ((q = xk(k, "Font"))) {
        if ((s = xa(q, "FontName"))) o->font = bk_font(b, s);
        if (xa(q, "Size")) o->size = CLAMP((int)(xnum(q, "Size", 11) * 2 + .5), 2, 250);
        if (xa(q, "Color")) o->col = hex(xa(q, "Color")) == RGB(0) ? 0 : hex(xa(q, "Color"));
        static const char *const N[] = { "Bold", "Italic", "StrikeThrough" };
        static const int F[] = { C_BOLD, C_ITALIC, C_STRIKE };
        for (int i = 0; i < 3; i++)
            if ((s = xa(q, N[i]))) o->fl = yes(s) ? o->fl | F[i] : o->fl & ~F[i];
        if ((s = xa(q, "Underline"))) o->fl = strcmp(s, "None") ? o->fl | C_UNDER : o->fl & ~C_UNDER;
    }
    if ((q = xk(k, "Interior"))) {
        s = xa(q, "Pattern");
        if (s) {
            color fg = hex(xa(q, "PatternColor")), bg = hex(xa(q, "Color"));
            o->bg = !strcmp(s, "None") ? 0
                : !strcmp(s, "Solid")  ? bg
                                       : mix(bg ? bg : RGB(0xFFFFFF), fg ? fg : RGB(0), .35f);
        }
    }
    if ((q = xk(k, "NumberFormat"))) o->fmt = (s = xa(q, "Format")) ? fmt_id(b, format_of(s)) : 0;
}

static const struct xstyle *find(const struct xstyle *st, int n, const char *id) {
    return id && n ? bsearch(&(struct xstyle){ .id = id }, st, n, sizeof(*st), by_id) : NULL;
}

static void col_set(struct ws *w, int c, float pt, bool hide, int xf) {
    if (c >= w->ncol) {
        w->col = realloc(w->col, (c + 1) * sizeof(*w->col));
        memset(w->col + w->ncol, 0, (c + 1 - w->ncol) * sizeof(*w->col));
        w->ncol = c + 1;
    }
    if (pt > 0) w->col[c].w = clampf(pt, 2, 1000);
    w->col[c].hidden = hide, w->col[c].xf = xf;
}

static struct area rc_area(const char *s) {  // R1C1:R10C5
    struct area g = { 0, 0, -1, -1 };
    char *t = s ? a1_src(s, 0, 0) : NULL, *q = t ? strrchr(t, '!') : NULL;
    if (t && !area_parse(q ? q + 1 : t, &g)) g = (struct area){ 0, 0, -1, -1 };
    free(t);
    return g;
}

static void table_in(struct book *b, int sh, const struct xn *k, const struct xstyle *st, int nst) {
    struct ws *w = b->s[sh];
    const struct xn *t = xk(k, "Table");
    if (xa(t, "DefaultColumnWidth")) w->dw = clampf(xnum(t, "DefaultColumnWidth", w->dw), 5, 500);
    else w->dw = 48;
    if (xa(t, "DefaultRowHeight")) w->dh = clampf(xnum(t, "DefaultRowHeight", w->dh), 3, 400);
    const struct xstyle *base = find(st, nst, xa(t, "StyleID")), *y;
    int at = 0;
    for (const struct xn *q = xk(t, "Column"); q && at < MAXCOL; q = xnext(q)) {
        at = MAX((int)xnum(q, "Index", at + 1), 1) - 1;
        int to = at + CLAMP((int)xnum(q, "Span", 0), 0, MAXCOL);
        y = find(st, nst, xa(q, "StyleID"));
        for (; at <= to && at < MAXCOL; at++) col_set(w, at, xnum(q, "Width", 0), yes(xa(q, "Hidden")), y ? y->xf : 0);
    }
    int r = 0;
    struct across acr = { 0 };
    for (const struct xn *q = xk(t, "Row"); q && r < MAXROW; q = xnext(q)) {
        r = MAX((int)xnum(q, "Index", r + 1), r + 1) - 1;
        int span = CLAMP((int)xnum(q, "Span", 0), 0, 5000);
        const struct xstyle *ry = find(st, nst, xa(q, "StyleID"));
        float h = xnum(q, "Height", 0);
        const char *fit = xa(q, "AutoFitHeight");
        for (int i = r; i <= r + span && i < MAXROW; i++) {
            if (!(h > 0) && !ry && !xa(q, "Hidden")) break;
            struct wrow *o = own_row(w, i);
            if (h > 0 && fit && !yes(fit)) o->h = clampf(h, 1, 409);
            o->hidden = yes(xa(q, "Hidden"));
            if (ry) o->xf = ry->xf;
        }
        int c = 0;
        for (const struct xn *e = xk(q, "Cell"); e && c < MAXCOL; e = xnext(e), c++) {
            c = MAX((int)xnum(e, "Index", c + 1), c + 1) - 1;
            if (c >= MAXCOL || r >= MAXROW) break;
            y = find(st, nst, xa(e, "StyleID"));
            if (!y) y = ry;
            if (!y && c < w->ncol && w->col[c].xf) y = NULL;
            else if (!y) y = base;
            int xf = y ? y->xf : c < w->ncol ? w->col[c].xf : 0;
            int down = CLAMP((int)xnum(e, "MergeDown", 0), 0, MAXROW - 1 - r),
                side = CLAMP((int)xnum(e, "MergeAcross", 0), 0, MAXCOL - 1 - c);
            const struct xn *d = xk(e, "Data");
            const char *type = xa(d, "Type"), *src = xa(e, "Formula");
            struct str s = { 0 };
            put(&s, "", 0);
            if (d) xtext(d, &s);
            bool has = src || (d && s.n);
            across_in(w, &acr, r, c, y && y->across, has);
            struct val v = { .t = V_TEXT };
            struct sstr *own = NULL;
            if (type && !strcmp(type, "Number")) v = (struct val){ .t = V_NUM, .n = strtod(s.b, NULL) };
            else if (type && !strcmp(type, "Boolean")) v = (struct val){ .t = V_BOOL, .n = atoi(s.b) != 0 };
            else if (type && !strcmp(type, "DateTime")) v = (struct val){ .t = V_NUM, .n = day_of(s.b) };
            else if (type && !strcmp(type, "Error")) v = (struct val){ .t = V_ERR, .n = err_no(s.b) };
            else if (has) own = ss_new(s.b, s.n), v.s = own->s;
            char *f = src ? a1_src(src + (*src == '='), r, c) : NULL;
            if (f && fm_known(f)) cell_formula(w, r, c, f);
            else if (has) {
                cell_set(w, r, c, v);
                if (f) b->lost |= SL_FORMULAS;
            }
            if (own) ss_free(own);
            free(f);
            free(s.b);
            if (xf || has) {
                struct wcell *o = cell_own(w, r, c);
                o->xf = xf;
                for (int i = 0; (down || side) && xf && i <= MIN(down, 200); i++)
                    for (int j = 0; j <= MIN(side, 200); j++)
                        if (i || j) cell_own(w, r + i, c + j)->xf = xf;
            }
            if (down || side) {
                w->join = realloc(w->join, (w->njoin + 1) * sizeof(*w->join));
                w->join[w->njoin++] = (struct area){ r, c, r + down, c + side };
                acr.on = false;
            }
            if (xk(e, "Comment")) b->lost |= SL_NOTES;
            c += side;
        }
        r += span + 1;
    }
    across_in(w, &acr, -1, 0, false, false);
    const struct xn *o = xk(k, "WorksheetOptions"), *g;
    if (xk(o, "FreezePanes")) {
        struct str s = { 0 };
        if ((g = xk(o, "SplitHorizontal"))) xtext(g, &s), w->fr = s.b ? CLAMP(atoi(s.b), 0, 100) : 0;
        s.n = 0;
        if ((g = xk(o, "SplitVertical"))) xtext(g, &s), w->fc = s.b ? CLAMP(atoi(s.b), 0, 50) : 0;
        free(s.b);
    }
    w->nolines = xk(o, "DoNotDisplayGridlines") != NULL;
    if ((g = xk(o, "Visible"))) {
        struct str s = { 0 };
        xtext(g, &s);
        w->hidden = s.b && strstr(s.b, "Hidden");
        free(s.b);
    }
    if ((g = xk(o, "PageSetup"))) {
        const char *way = xa(xk(g, "Layout"), "Orientation");
        w->pg.turn = !way ? 0 : !strcmp(way, "Landscape") ? 2 : 1;
        const struct xn *m = xk(g, "PageMargins");
        if (m)
            w->pg.ml = xnum(m, "Left", .7) * 72, w->pg.mr = xnum(m, "Right", .7) * 72,
            w->pg.mt = xnum(m, "Top", .75) * 72, w->pg.mb = xnum(m, "Bottom", .75) * 72;
    }
    struct area f = rc_area(xa(xk(k, "AutoFilter"), "Range"));
    if (f.r1 > f.r0) w->filter = f, w->filtering = true;
    if (xk(k, "ConditionalFormatting")) b->lost |= SL_RULES;
}

bool x2003_is(const char *s, size_t n) {
    n = MIN(n, 4000);
    const char *p = memmem(s, n, "<Workbook", 9);
    if (!p) p = memmem(s, n, ":Workbook", 9);
    return p && memmem(p, n - (p - s), "urn:schemas-microsoft-com:office:spreadsheet", 44);
}

int x2003_load(struct book *b, const char *s, size_t n, char *err, int en) {
    struct xml *x = xml_parse(s, n);
    const struct xn *root = x ? xk(x->root, "Workbook") : NULL;
    if (!root || !xk(root, "Worksheet")) {
        xml_free(x);
        snprintf(err, en, "The file is damaged.");
        return -1;
    }
    int nst = 0;
    for (const struct xn *k = xk(root, "Styles/Style"); k; k = xnext(k)) nst++;
    struct xstyle *st = calloc(nst + 1, sizeof(*st));
    struct xf base = { .size = 22 };
    bool no = false;
    for (const struct xn *k = xk(root, "Styles/Style"); k; k = xnext(k))
        if (xa(k, "ID") && !strcmp(xa(k, "ID"), "Default")) {
            base.size = 20;  // what is meant when the file does not say it
            look_of(b, k, &base, &no);
            b->xf[0] = base;
        }
    nst = 0;
    for (const struct xn *k = xk(root, "Styles/Style"); k; k = xnext(k)) {
        if (!xa(k, "ID")) continue;
        struct xf o = base;
        bool across = false;
        const char *up = xa(k, "Parent");
        for (const struct xn *q = up ? xk(root, "Styles/Style") : NULL; q; q = xnext(q))
            if (xa(q, "ID") && !strcmp(xa(q, "ID"), up)) look_of(b, q, &o, &across);
        look_of(b, k, &o, &across);
        st[nst++] = (struct xstyle){ xa(k, "ID"), xf_id(b, o), across };
    }
    qsort(st, nst, sizeof(*st), by_id);
    int sh = 0;
    for (const struct xn *k = xk(root, "Worksheet"); k && sh < 250; k = xnext(k), sh++) {
        const char *nm = xa(k, "Name");
        if (sh) ws_new(b, nm ? nm : NULL, sh);
        else if (nm && *nm) snprintf(b->s[0]->name, sizeof(b->s[0]->name), "%s", nm);
    }
    for (const struct xn *k = xk(root, "Names/NamedRange"); k; k = xnext(k)) {
        const char *nm = xa(k, "Name"), *to = xa(k, "RefersTo");
        if (!nm || !to || *nm == '_' || !strcmp(nm, "Print_Area") || !strcmp(nm, "Print_Titles")) continue;
        char *f = a1_src(to + (*to == '='), 0, 0);
        if (fm_known(f)) bk_name(b, nm, f);
        free(f);
    }
    sh = 0;
    for (const struct xn *k = xk(root, "Worksheet"); k && sh < b->ns; k = xnext(k), sh++) table_in(b, sh, k, st, nst);
    const struct xn *act = xk(root, "ExcelWorkbook/ActiveSheet");
    if (act) {
        struct str t = { 0 };
        xtext(act, &t);
        if (t.b) b->cur = CLAMP(atoi(t.b), 0, b->ns - 1);
        free(t.b);
    }
    while (b->cur < b->ns - 1 && b->s[b->cur]->hidden) b->cur++;
    free(st);
    xml_free(x);
    return 0;
}

bool web_is(const char *s, size_t n) {  // a page with a table in it, whatever the file calls itself
    size_t i = n > 2 && !memcmp(s, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (i < n && isspace((u8)s[i])) i++;
    if (i >= n || s[i] != '<') return false;
    for (size_t k = i; k + 6 < n; k++)
        if (s[k] == '<' && !strncasecmp(s + k + 1, "table", 5) && !wordy(s[k + 6])) return true;
    return false;
}

int web_load(struct book *b, const char *path, char *err, int en) {
    struct rdoc *d = rd_new();
    int r = doc_load(d, path, err, en);
    if (!r) {
        snprintf(d->title, sizeof(d->title), "%s", base_name(path));
        char *e = strrchr(d->title, '.');
        if (e && e > d->title) *e = 0;
        doc_cells(b, d, false);
    }
    rd_free(d);
    return r;
}
