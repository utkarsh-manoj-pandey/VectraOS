// SPDX-License-Identifier: GPL-3.0-or-later
// Writes tables as OpenDocument (ods): values, formulas, number formats, looks, charts; reads its charts and views.
#include "odf.h"
#include "sheet.h"

#define safe(o, s) xsafe(o, s, -1)

static void sheet_name(struct str *o, const char *n) {  // $'My table'
    bool plain = *n && !isdigit((u8)*n);
    for (const char *p = n; *p; p++) plain &= isalnum((u8)*p) || *p == '_' || (u8)*p >= 0x80;
    struct str t = { 0 };
    put(&t, plain ? "" : "'", -1);
    for (const char *p = n; *p; p++) put(&t, *p == '\'' ? "''" : p, *p == '\'' ? 2 : 1);
    if (!plain) put(&t, "'", 1);
    safe(o, t.b);
    free(t.b);
}

static void place(struct str *o, struct book *b, int sh, struct area g) {  // Table1.A1:Table1.B5
    char a[8], e[8];
    col_name(a, g.c0);
    col_name(e, g.c1);
    sheet_name(o, b->s[sh]->name);
    putf(o, ".%s%d", a, g.r0 + 1);
    if (g.r0 == g.r1 && g.c0 == g.c1) return;
    put(o, ":", 1);
    sheet_name(o, b->s[sh]->name);
    putf(o, ".%s%d", e, g.r1 + 1);
}

// functions that were new in 2010 or later but belong to the standard of these files
static const char *const PLAIN[] = { "ACOT", "ACOTH", "ARABIC", "BASE", "BINOM.DIST.RANGE", "BITAND", "BITLSHIFT",
    "BITOR", "BITRSHIFT", "BITXOR", "COMBINA", "COT", "COTH", "CSC", "CSCH", "DAYS", "DECIMAL", "GAMMA", "GAUSS",
    "IFNA", "ISFORMULA", "MUNIT", "NUMBERVALUE", "PDURATION", "PERMUTATIONA", "PHI", "RRI", "SEC", "SECH", "SHEET",
    "SHEETS", "UNICHAR", "UNICODE", "XOR", "FORMULA" };

static void src_out(struct str *o, const char *s) {  // SUM(A1:B2,Other!C3) as of:=SUM([.A1:.B2];[$Other.C3])
    put(o, "of:=", 4);
    int at = 0, done = 0, brace = 0;
    struct tok t;
    for (;;) {
        at = fm_tok(s, at, &t);
        esc(o, s + done, t.a - done);
        done = t.b;
        if (t.t == TK_END) break;
        if (t.t == TK_REF) {
            put(o, "[", 1);
            const char *q = s + t.a;
            if (t.shn) {
                put(o, "$", 1);
                esc(o, s + t.sha, t.shn);
                q = s + t.sha + t.shn + 1;
            }
            static const char *const D[] = { "", "$" };
            char a[8], e[8];
            col_name(a, t.g.c0);
            col_name(e, t.g.c1);
            putf(o, ".%s%s%s%d", D[(t.abs & 2) != 0], a, D[(t.abs & 1) != 0], t.g.r0 + 1);
            if (t.range) putf(o, ":.%s%s%s%d", D[(t.abs & 8) != 0], e, D[(t.abs & 4) != 0], t.g.r1 + 1);
            (void)q;
            put(o, "]", 1);
            continue;
        }
        if (t.t == TK_FUNC) {
            const struct func *f = func_find(s + t.a, t.b - t.a);
            bool ms = f && func_new(f) && strncmp(s + t.a, "COM.", 4);
            for (int i = 0; ms && i < LEN(PLAIN); i++)
                if (!strcmp(PLAIN[i], f->name)) ms = false;
            if (ms) put(o, "COM.MICROSOFT.", -1);
        }
        if (t.t == TK_OP && (t.op == '{' || t.op == '}')) brace += t.op == '{' ? 1 : -1;
        if (t.t == TK_OP && t.op == ',') put(o, ";", 1);
        else if (t.t == TK_OP && t.op == ';' && brace > 0) put(o, "|", 1);
        else esc(o, s + t.a, t.b - t.a);
    }
}

// ---- number formats: "#,##0.00;[Red]-0.0" and "d mmm yyyy" as styles ------------------------------
static int next_piece(const char *s, int i, struct str *lit) {  // quoted and escaped text goes into lit
    lit->n = 0;
    if (s[i] == '"') {
        int j = i + 1;
        while (s[j] && s[j] != '"') j++;
        if (j > i + 1) put(lit, s + i + 1, j - i - 1);
        return (s[j] ? j + 1 : j) - i;
    }
    u32 c;
    if (s[i] == '\\' && s[i + 1]) {
        int l = utf8_get(s + i + 1, &c);
        put(lit, s + i + 1, l);
        return 1 + l;
    }
    if ((s[i] == '_' || s[i] == '*') && s[i + 1]) {
        if (s[i] == '_') put(lit, " ", 1);
        return 1 + utf8_get(s + i + 1, &c);
    }
    if (s[i] == '[') {
        int j = i;
        while (s[j] && s[j] != ']') j++;
        // [$€-407] is a sign of a currency
        if (s[i + 1] == '$') {
            int k = i + 2;
            while (k < j && s[k] != '-') k++;
            put(lit, s + i + 2, k - i - 2);
        }
        return (s[j] ? j + 1 : j) - i;
    }
    return 0;
}

static void lit_out(struct str *o, struct str *t) {
    if (!t->n) return;
    put(o, "<number:text>", -1);
    xsafe(o, t->b, t->n);
    put(o, "</number:text>", -1);
    t->n = 0;
}

static bool section_out(
    struct str *o, const char *name, const char *s, int n, const char *maps) {  // one part of a format as a style
    char *c = strndup(s, n);
    struct str in = { 0 }, lit = { 0 }, txt = { 0 }, head = { 0 };
    bool day = false, date = false, elapsed = false, pct = false, half = false, text = false, sci = false, first = true,
         group = false;
    int ints = 0, dec = -1, opt = 0, expo = 0, num = -1, slash = 0, frac = 0;
    const char *col = NULL;
    for (int i = 0, l; c[i]; i += MAX(l, 1)) {
        if ((l = next_piece(c, i, &lit))) {
            static const char *const C[][2] = { { "[Black]", "#000000" }, { "[Blue]", "#2563eb" },
                { "[Cyan]", "#0891b2" }, { "[Green]", "#15803d" }, { "[Magenta]", "#c026d3" }, { "[Red]", "#dc2626" },
                { "[White]", "#ffffff" }, { "[Yellow]", "#ca8a04" } };
            for (int k = 0; k < LEN(C); k++)
                if (!strncasecmp(c + i, C[k][0], strlen(C[k][0]))) col = C[k][1];
            if (c[i] == '[' && c[i + 1] && strchr("hmsHMS", c[i + 1]) && c[i + 1] != '$' &&
                (c[i + 2] == ']' || c[i + 3] == ']'))
                elapsed = date = true;
            continue;
        }
        if (strchr("ymdhsYMDHS", c[i])) date = true;
        if (strchr("ymdYMD", c[i])) day = true;
        if (!strncasecmp(c + i, "am/pm", 5) || !strncasecmp(c + i, "a/p", 3)) {
            half = date = true;
            l = c[i + 1] == '/' ? 3 : 5;
        } else if (!strncasecmp(c + i, "general", 7)) l = 7;
        else if ((c[i] == 'E' || c[i] == 'e') && (c[i + 1] == '+' || c[i + 1] == '-')) sci = true;
        else if (c[i] == '%') pct = true;
        else if (c[i] == '@') text = true;
        else if (c[i] == '/' && !date) slash = i;
    }
    if (col) putf(&head, "<style:text-properties fo:color=\"%s\"/>", col);
    bool minute = false;
    for (int i = 0, l; c[i]; i += l) {
        if ((l = next_piece(c, i, &lit))) {
            if (elapsed && c[i] == '[' && c[i + 1] != '$' && strchr("hmsHMS", c[i + 1])) {
                lit_out(&in, &txt);
                int k = tolower((u8)c[i + 1]);
                putf(&in, "<number:%s%s/>",
                    k == 'h'       ? "hours"
                        : k == 'm' ? "minutes"
                                   : "seconds",
                    c[i + 2] == ']' ? "" : " number:style=\"long\"");
                minute = k == 'h';
            } else if (lit.n) put(&txt, lit.b, lit.n);
            continue;
        }
        l = 1;
        if (date) {
            int k = tolower((u8)c[i]);
            if (half && (!strncasecmp(c + i, "am/pm", 5) || !strncasecmp(c + i, "a/p", 3))) {
                lit_out(&in, &txt);
                put(&in, "<number:am-pm/>", -1);
                l = c[i + 1] == '/' ? 3 : 5;
                continue;
            }
            if (strchr("ymdhs", k)) {
                while (tolower((u8)c[i + l]) == k) l++;
                lit_out(&in, &txt);
                const char *lg = l > 1 ? " number:style=\"long\"" : "";
                if (k == 'm') {  // minutes after hours or before seconds
                    int j = i + l;
                    while (c[j] && !isalpha((u8)c[j])) j++;
                    if (l < 3 && (minute || tolower((u8)c[j]) == 's')) putf(&in, "<number:minutes%s/>", lg);
                    else if (l < 3) putf(&in, "<number:month%s/>", lg);
                    else putf(&in, "<number:month number:textual=\"true\"%s/>", l == 4 ? lg : "");
                    minute = false;
                } else if (k == 'y') putf(&in, "<number:year%s/>", l > 2 ? lg : "");
                else if (k == 'd' && l < 3) putf(&in, "<number:day%s/>", lg);
                else if (k == 'd') putf(&in, "<number:day-of-week%s/>", l > 3 ? lg : "");
                else if (k == 'h') {
                    putf(&in, "<number:hours%s/>", lg);
                    minute = true;
                } else {
                    int d = 0;
                    if (c[i + l] == '.' && c[i + l + 1] == '0')
                        while (c[i + l + 1 + d] == '0') d++;
                    putf(&in, d ? "<number:seconds%s number:decimal-places=\"%d\"/>" : "<number:seconds%s/>", lg, d);
                    if (d) l += d + 1;
                    minute = false;
                }
                continue;
            }
        } else if (!strncasecmp(c + i, "general", 7)) {
            lit_out(&in, &txt);
            put(&in, "<number:number number:min-integer-digits=\"1\"/>", -1);
            num = 0;
            l = 7;
            continue;
        } else if (c[i] == '@') {
            lit_out(&in, &txt);
            put(&in, "<number:text-content/>", -1);
            continue;
        } else if (strchr("0#?.,", c[i]) && num < 0) {  // all digits are one number
            lit_out(&in, &txt);
            int j = i;
            bool point = false;
            for (; c[j] &&
                (strchr("0#?.,", c[j]) || (sci && strchr("Ee+-", c[j])) ||
                    (slash && (c[j] == ' ' || c[j] == '/' || isdigit((u8)c[j]))));
                j++) {
                if (sci && (c[j] == 'E' || c[j] == 'e')) {
                    for (j += 2; c[j] == '0' || c[j] == '#'; j++) expo++;
                    break;
                }
                if (slash && j >= slash) {
                    if (c[j] != '/') frac++;
                    continue;
                }
                if (c[j] == '.') point = true, dec = 0;
                else if (c[j] == ',') group |= strchr("0#?", c[j + 1]) && c[j + 1];
                else if (point) dec++, opt += c[j] != '0';
                else if (!slash) ints += c[j] == '0';
            }
            l = j - i;
            num = 0;
            if (slash) {
                int whole = 0, digits = atoi(c + slash + 1);
                for (int k = i; k < slash; k++) whole |= c[k] == ' ';
                putf(&in, "<number:fraction%s number:min-numerator-digits=\"%d\"",
                    whole ? " number:min-integer-digits=\"0\"" : "", MAX(1, frac));
                if (digits > 0) putf(&in, " number:denominator-value=\"%d\"/>", digits);
                else putf(&in, " number:min-denominator-digits=\"%d\"/>", MAX(1, frac));
            } else {
                putf(&in, "<number:%s number:min-integer-digits=\"%d\" number:decimal-places=\"%d\"",
                    sci ? "scientific-number" : "number", ints, MAX(0, dec));
                if (opt) putf(&in, " number:min-decimal-places=\"%d\"", MAX(0, dec) - opt);
                if (group) put(&in, " number:grouping=\"true\"", -1);
                if (sci) putf(&in, " number:min-exponent-digits=\"%d\"", MAX(1, expo));
                put(&in, "/>", 2);
            }
            continue;
        } else if (strchr("0#?.,", c[i])) continue;
        u32 u;
        l = utf8_get(c + i, &u);
        put(&txt, c + i, l);
        first = false;
    }
    lit_out(&in, &txt);
    (void)first;
    const char *kind = date ? day ? "date-style" : "time-style"
        : pct               ? "percentage-style"
        : text && num < 0   ? "text-style"
                            : "number-style";
    putf(o, "<number:%s style:name=\"%s\"%s>%s%s%s</number:%s>", kind, name,
        elapsed ? " number:truncate-on-overflow=\"false\"" : "", head.b ? head.b : "", in.b ? in.b : "", maps, kind);
    free(c);
    free(in.b);
    free(lit.b);
    free(txt.b);
    free(head.b);
    return date;
}

static void format_out(struct str *o, int id, const char *code) {  // the style N<id>
    const char *s[4];
    int n[4], k = 0;
    struct str lit = { 0 };
    for (const char *p = code;; p++) {
        s[k] = p;
        int i = 0, l;
        while (p[i] && p[i] != ';') i += (l = next_piece(p, i, &lit)) ? l : 1;
        n[k++] = i;
        p += i;
        if (!*p || k == 4) break;
    }
    free(lit.b);
    char nm[24], maps[300] = "";
    if (k > 1) {  // the parts for negative numbers and zero
        for (int i = 1; i < MIN(k, 3); i++) {
            if (!n[i]) continue;
            snprintf(nm, sizeof(nm), "N%dP%d", id, i);
            section_out(o, nm, s[i], n[i], "");
            snprintf(maps + strlen(maps), sizeof(maps) - strlen(maps),
                "<style:map style:condition=\"value()%s0\" style:apply-style-name=\"%s\"/>", i == 1 ? "&lt;" : "=", nm);
        }
    }
    snprintf(nm, sizeof(nm), "N%d", id);
    section_out(o, nm, s[0], n[0], maps);
}

// ---- cells ----------------------------------------------------------------------------------------
static void look_out(struct odf *f, struct book *b, struct str *o, const char *name, const struct xf *x, bool base) {
    putf(o, "<style:style style:name=\"%s\" style:family=\"table-cell\"", name);
    if (!base) put(o, " style:parent-style-name=\"Default\"", -1);
    if (x->fmt && *b->fmt[x->fmt] && strcasecmp(b->fmt[x->fmt], "General"))
        putf(o, " style:data-style-name=\"N%d\"", x->fmt + 100);
    put(o, "><style:table-cell-properties style:text-align-source=\"", -1);
    put(o, x->align == CA_AUTO ? "value-type\"" : "fix\"", -1);
    if (x->bg) putf(o, " fo:background-color=\"#%06x\"", x->bg & 0xFFFFFF);
    static const char *const SIDE[] = { "top", "right", "bottom", "left" },
                             *const BO[] = { "none", "0.5pt solid", "1.5pt solid", "0.5pt dashed", "2pt double" };
    for (int i = 0; i < 4; i++)
        if (x->b[i])
            putf(o, " fo:border-%s=\"%s #%06x\"", SIDE[i], BO[MIN(x->b[i], 4)],
                (x->bc ? x->bc : RGB(0x404040)) & 0xFFFFFF);
    if (x->wrap) put(o, " fo:wrap-option=\"wrap\"", -1);
    putf(o, " style:vertical-align=\"%s\"/>",
        x->valign == CV_TOP          ? "top"
            : x->valign == CV_MIDDLE ? "middle"
                                     : "bottom");
    if (x->align || x->indent)
        putf(o, "<style:paragraph-properties fo:text-align=\"%s\" fo:margin-left=\"%dpt\"/>",
            x->align == CA_CENTER      ? "center"
                : x->align == CA_RIGHT ? "end"
                                       : "start",
            x->indent * 9);
    put(o, "<style:text-properties style:font-name=\"", -1);
    safe(o, odf_font(f, b->font[x->font < b->nfont ? x->font : 0]));
    putf(o, "\" fo:font-size=\"%gpt\"", x->size / 2.0);
    if (x->col) putf(o, " fo:color=\"#%06x\"", x->col & 0xFFFFFF);
    if (x->fl & C_BOLD) put(o, " fo:font-weight=\"bold\"", -1);
    if (x->fl & C_ITALIC) put(o, " fo:font-style=\"italic\"", -1);
    if (x->fl & C_UNDER)
        put(o,
            " style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"",
            -1);
    if (x->fl & C_STRIKE) put(o, " style:text-line-through-style=\"solid\"", -1);
    put(o, "/></style:style>", -1);
}

static void cell_out(struct str *o, struct book *b, int sh, int r, const struct wcell *k) {
    char t[4096];
    struct val v;
    cell_text(b, sh, r, k->col, t, sizeof(t), NULL, &v);
    const char *code = b->fmt[b->xf[k->xf].fmt], *s = t;
    if (k->t == V_FORM) {
        put(o, " table:formula=\"", -1);
        src_out(o, k->f->src);
        put(o, "\"", 1);
    } else if (k->t == V_ERR) putf(o, " table:formula=\"of:=%s\"", err_name(k->n));
    if (v.t == V_NUM) {
        double n = v.n;
        if (fmt_date(code) && n >= 0 && n < 2958466) {
            bool day = false;
            struct str lit = { 0 };
            for (int i = 0, l; code[i] && code[i] != ';'; i += l ? l : 1)
                if (!(l = next_piece(code, i, &lit)) && strchr("ymdYMD", code[i])) {
                    // "m" next to hours or seconds alone does not make a day
                    if (tolower((u8)code[i]) != 'm' || !(strpbrk(code, "hHsS"))) day = true;
                }
            free(lit.b);
            long sec = lround((n - floor(n)) * 86400);
            double d = floor(n);
            if (day) {
                int y, m, q, wd;
                if (sec == 86400) sec = 0, d++;
                day_split(d, &y, &m, &q, &wd);
                putf(o, " office:value-type=\"date\" office:date-value=\"%04d-%02d-%02d", y, m, q);
                if (sec) putf(o, "T%02ld:%02ld:%02ld", sec / 3600, sec / 60 % 60, sec % 60);
                put(o, "\"", 1);
            } else {
                double all = n * 86400;
                long h = all / 3600;
                putf(o, " office:value-type=\"time\" office:time-value=\"PT%02ldH%02dM%.10gS\"", h,
                    (int)((all - h * 3600.0) / 60), round(fmod(all, 60) * 1e6) / 1e6);
            }
        } else
            putf(o, " office:value-type=\"%s\" office:value=\"%s\"",
                strchr(code, '%') && !strchr(code, '"') ? "percentage" : "float", num_str(n));
    } else if (v.t == V_BOOL)
        putf(o, " office:value-type=\"boolean\" office:boolean-value=\"%s\"", v.n ? "true" : "false");
    else if (v.t == V_ERR)
        put(o, " office:value-type=\"string\" office:string-value=\"\" calcext:value-type=\"error\"", -1);
    else if (v.t == V_TEXT) {
        put(o, " office:value-type=\"string\"", -1);
        if (k->t == V_FORM) {
            put(o, " office:string-value=\"", -1);
            safe(o, v.s ? v.s : "");
            put(o, "\"", 1);
        }
        s = v.s ? v.s : "";
    } else {
        put(o, "/>", 2);
        return;
    }
    put(o, ">", 1);
    while (true) {
        int l = strcspn(s, "\n");
        put(o, "<text:p>", -1);
        odf_span(o, s, l);
        put(o, "</text:p>", -1);
        if (!s[l]) break;
        s += l + 1;
    }
    put(o, "</table:table-cell>", -1);
}

// ---- charts -----------------------------------------------------------------------------------------
static void chart_title(struct str *o, const char *tag, const char *t, const char *style) {
    if (!*t) return;
    putf(o, "<chart:%s chart:style-name=\"%s\"><text:p>", tag, style);
    safe(o, t);
    putf(o, "</text:p></chart:%s>", tag);
}

// The place of a series: in a table of the file or, col >= 0, in the small table that the chart takes along.
static void spot(struct str *o, struct book *b, const struct cref *q, int col, int r0, int r1) {
    if (col < 0) {
        place(o, b, q->sh, q->g);
        return;
    }
    char a[8];
    col_name(a, col);
    putf(o, "local-table.$%s$%d", a, r0 + 1);
    if (r1 > r0) putf(o, ":.$%s$%d", a, r1 + 1);
}

static void local_cell(struct str *o, struct book *b, const struct cref *q, int i, bool words) {
    int w = q->g.c1 - q->g.c0 + 1, n = q->sh < 0 ? 0 : (q->g.r1 - q->g.r0 + 1) * w;
    if (i >= n) {
        put(o, "<table:table-cell><text:p/></table:table-cell>", -1);
        return;
    }
    int r = q->g.r0 + i / w, c = q->g.c0 + i % w;
    struct val v = bk_val(b, q->sh, r, c);
    char t[300];
    cell_text(b, q->sh, r, c, t, sizeof(t), NULL, NULL);
    if (v.t == V_NUM && !words)
        putf(o, "<table:table-cell office:value-type=\"float\" office:value=\"%.15g\"><text:p>", v.n);
    else put(o, words ? "<table:table-cell office:value-type=\"string\"><text:p>" : "<table:table-cell><text:p>", -1);
    safe(o, words || v.t == V_NUM ? t : "");
    put(o, "</text:p></table:table-cell>", -1);
}

static void local_table(
    struct str *o, struct book *b, const struct cser *sr, int ns, const struct cref *cat, bool scat) {
    int rows = cat->sh >= 0 && !scat ? cat->g.r1 - cat->g.r0 + 1 : 0;
    if (rows == 1) rows = cat->g.c1 - cat->g.c0 + 1;
    for (int i = 0; i < ns; i++) {
        const struct area *g = &sr[i].at[CR_VAL].g;
        rows = MAX(rows, (g->r1 - g->r0 + 1) * (g->c1 - g->c0 + 1));
    }
    rows = MIN(rows, 5000);
    putf(o,
        "<table:table table:name=\"local-table\"><table:table-header-columns><table:table-column/></table:table-header-columns><table:table-columns><table:table-column table:number-columns-repeated=\"%d\"/></table:table-columns><table:table-header-rows><table:table-row><table:table-cell><text:p/></table:table-cell>",
        MAX(1, ns * (scat ? 2 : 1)));
    for (int i = 0; i < ns; i++) {
        char t[60];
        chart_name(b, &sr[i], i, t);
        for (int k = 0; k < (scat ? 2 : 1); k++) {
            put(o, "<table:table-cell office:value-type=\"string\"><text:p>", -1);
            safe(o, k ? "" : t);
            put(o, "</text:p></table:table-cell>", -1);
        }
    }
    put(o, "</table:table-row></table:table-header-rows><table:table-rows>", -1);
    struct cref one = *cat;  // of several columns with names the first one
    if (one.g.r1 > one.g.r0) one.g.c1 = one.g.c0;
    if (scat) one.sh = -1;
    for (int r = 0; r < rows; r++) {
        put(o, "<table:table-row>", -1);
        local_cell(o, b, &one, r, true);
        for (int i = 0; i < ns; i++) {
            local_cell(o, b, &sr[i].at[CR_VAL], r, false);
            if (!scat) continue;
            if (sr[i].at[CR_X].sh >= 0) local_cell(o, b, &sr[i].at[CR_X], r, false);
            else
                putf(o,
                    "<table:table-cell office:value-type=\"float\" office:value=\"%d\"><text:p>%d</text:p></table:table-cell>",
                    r + 1, r + 1);
        }
        put(o, "</table:table-row>", -1);
    }
    put(o, "</table:table-rows></table:table>", -1);
}

// local: with its data, as a part of a text or a slide; ink: of the texts there, which have no white paper below them
static void chart_out(struct odf *f, struct book *b, const struct chart *k, int id, bool local, color ink) {
    static const char *const CLASS[] = { "bar", "bar", "line", "area", "circle", "ring", "scatter" };
    const color *pal = k->own[0] ? k->own : chart_colors[k->palette];
    int kd = k->kind;
    bool rounds = kd == CH_PIE || kd == CH_DONUT, scat = kd == CH_SCATTER;
    struct cser *sr;
    struct cref cat;
    int ns = chart_parts(b, k, &sr, &cat);
    u32 lined = kd == CH_COLUMN || kd == CH_AREA ? k->lined : 0;
    if (rounds) ns = MIN(ns, 1);
    bool turn = ns && sr[0].at[CR_VAL].g.r0 == sr[0].at[CR_VAL].g.r1 && sr[0].at[CR_VAL].g.c1 > sr[0].at[CR_VAL].g.c0;
    struct str s = { 0 }, body = { 0 };
    odf_head(&s, "document-content");
    put(&s, "<office:automatic-styles>", -1);
    float fs = local ? 1.5f : 1;  // on slides everything is larger
    u32 col = ink & 0xFFFFFF, lines = 0xc8c8c8, faint = 0xe6e6e6;
    if (local) {
        color back = luma(ink) > 0.5f ? RGB(0x20242C) : RGB(0xFFFFFF);
        lines = mix(back, ink | 0xFF000000, 0.4f) & 0xFFFFFF;
        faint = mix(back, ink | 0xFF000000, 0.18f) & 0xFFFFFF;
        put(&s,
            "<style:style style:name=\"ch1\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>",
            -1);
    } else
        put(&s,
            "<style:style style:name=\"ch1\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#d8dce2\" draw:fill=\"solid\" draw:fill-color=\"#ffffff\"/></style:style>",
            -1);
    putf(&s,
        "<style:style style:name=\"ch2\" style:family=\"chart\"><style:text-properties fo:font-size=\"%gpt\" fo:font-weight=\"bold\" fo:color=\"#%06x\"/></style:style>",
        13 * fs, col);
    putf(&s,
        "<style:style style:name=\"ch3\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties fo:font-size=\"%gpt\" fo:color=\"#%06x\"/></style:style>",
        9 * fs, col);
    putf(&s,
        "<style:style style:name=\"ch4\" style:family=\"chart\"><style:chart-properties chart:vertical=\"%s\" chart:stacked=\"%s\" chart:series-source=\"%s\" chart:symbol-type=\"%s\" chart:interpolation=\"%s\" chart:angle-offset=\"90\"%s/></style:style>",
        kd == CH_BAR ? "true" : "false", k->stacked && !rounds && !scat ? "true" : "false", turn ? "rows" : "columns",
        kd == CH_LINE || scat ? "automatic" : "none", k->smooth ? "cubic-spline" : "linear",
        k->labels ? rounds ? " chart:data-label-number=\"percentage\"" : " chart:data-label-number=\"value\"" : "");
    putf(&s,
        "<style:style style:name=\"ch5\" style:family=\"chart\"><style:chart-properties chart:display-label=\"true\" chart:reverse-direction=\"%s\" chart:text-overlap=\"false\"/><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#%06x\"/><style:text-properties fo:font-size=\"%gpt\" fo:color=\"#%06x\"/></style:style>",
        kd == CH_BAR ? "true" : "false", lines, 9 * fs, col);
    putf(&s,
        "<style:style style:name=\"ch6\" style:family=\"chart\"><style:chart-properties chart:display-label=\"true\" chart:reverse-direction=\"%s\" chart:axis-position=\"%s\"/><style:graphic-properties draw:stroke=\"none\"/><style:text-properties fo:font-size=\"%gpt\" fo:color=\"#%06x\"/></style:style>",
        rounds ? "true" : "false", kd == CH_BAR ? "end" : "start", 9 * fs, col);  // clockwise; bars: the numbers below
    put(&s,
        "<style:style style:name=\"ch8\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>",
        -1);
    putf(&s,
        "<style:style style:name=\"ch7\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#%06x\"/></style:style>",
        faint);
    for (int i = 0; i < 8; i++) {
        u32 c = pal[i] & 0xFFFFFF;
        if (kd == CH_LINE || scat || lined >> i & 1)
            putf(&s,
                "<style:style style:name=\"se%d\" style:family=\"chart\"><style:chart-properties chart:symbol-type=\"named-symbol\" chart:symbol-name=\"circle\" chart:symbol-width=\"6pt\" chart:symbol-height=\"6pt\"/><style:graphic-properties draw:stroke=\"%s\" svg:stroke-width=\"%gpt\" svg:stroke-color=\"#%06x\" draw:fill-color=\"#%06x\"/><style:text-properties fo:font-size=\"%gpt\" fo:color=\"#%06x\"/></style:style>",
                i, scat ? "none" : "solid", 2 * fs, c, c, 9 * fs, col);
        else
            putf(&s,
                "<style:style style:name=\"se%d\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"%s\" svg:stroke-color=\"#ffffff\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"/><style:text-properties fo:font-size=\"%gpt\" fo:color=\"#%06x\"/></style:style>",
                i, rounds ? "solid" : "none", c, 9 * fs, col);
    }
    put(&s, "</office:automatic-styles><office:body><office:chart>", -1);
    putf(&body,
        "<chart:chart svg:width=\"%.5gpt\" svg:height=\"%.5gpt\" xlink:href=\"..\" xlink:type=\"simple\" chart:class=\"chart:%s\" chart:style-name=\"ch1\">",
        k->w, k->h, CLASS[kd]);
    chart_title(&body, "title", k->title, "ch2");
    if (k->legend) put(&body, "<chart:legend chart:legend-position=\"top\" chart:style-name=\"ch3\"/>", -1);
    put(&body, "<chart:plot-area chart:style-name=\"ch4\"", -1);
    if (!k->set && !local) {
        put(&body, " table:cell-range-address=\"", -1);
        place(&body, b, k->sh, area_clip(b->s[k->sh], k->data));
        putf(&body, "\" chart:data-source-has-labels=\"%s\"",
            k->head_row       ? k->head_col ? "both" : "row"
                : k->head_col ? "column"
                              : "none");
    }
    put(&body, ">", 1);
    put(&body, "<chart:axis chart:dimension=\"x\" chart:name=\"primary-x\" chart:style-name=\"ch5\">", -1);
    chart_title(&body, "title", k->xt, "ch3");
    if (cat.sh >= 0 && !scat) {
        put(&body, "<chart:categories table:cell-range-address=\"", -1);
        spot(
            &body, b, &cat, local ? 0 : -1, 1, cat.g.r1 > cat.g.r0 ? cat.g.r1 - cat.g.r0 + 1 : cat.g.c1 - cat.g.c0 + 1);
        put(&body, "\"/>", 3);
    }
    put(&body, "</chart:axis><chart:axis chart:dimension=\"y\" chart:name=\"primary-y\" chart:style-name=\"ch6\">", -1);
    chart_title(&body, "title", k->yt, "ch3");
    if (!rounds) put(&body, "<chart:grid chart:style-name=\"ch7\" chart:class=\"major\"/>", -1);
    put(&body, "</chart:axis>", -1);
    for (int q = 0; q < ns; q++) {
        const struct cref *v = &sr[q].at[CR_VAL], *nm = &sr[q].at[CR_NAME], *xs = &sr[q].at[CR_X];
        int np = (v->g.r1 - v->g.r0 + 1) * (v->g.c1 - v->g.c0 + 1);
        putf(&body,
            "<chart:series chart:style-name=\"se%d\" chart:class=\"chart:%s\" chart:values-cell-range-address=\"",
            q % 8,
            CLASS[q < 32 && lined >> q & 1 ? CH_LINE
                    : kd == CH_DONUT       ? CH_PIE
                                           : kd]);  // the series of a ring are circles
        int at = !local ? -1 : scat ? q * 2 + 1 : q + 1;
        spot(&body, b, v, at, 1, np);
        put(&body, "\"", 1);
        if (nm->sh >= 0 || local) {
            put(&body, " chart:label-cell-address=\"", -1);
            spot(&body, b, nm, at, 0, 0);
            put(&body, "\"", 1);
        } else if (*sr[q].name) {
            put(&body, " loext:label-string=\"&quot;", -1);
            safe(&body, sr[q].name);
            put(&body, "&quot;\"", -1);
        }
        put(&body, ">", 1);
        if (scat && (xs->sh >= 0 || local)) {
            put(&body, "<chart:domain table:cell-range-address=\"", -1);
            spot(&body, b, xs, local ? at + 1 : -1, 1, np);
            put(&body, "\"/>", 3);
        }
        if (rounds)
            for (int p = 0; p < MIN(np, 60); p++) putf(&body, "<chart:data-point chart:style-name=\"se%d\"/>", p % 8);
        else putf(&body, "<chart:data-point chart:repeated=\"%d\"/>", np);
        put(&body, "</chart:series>", -1);
    }
    put(&body, "<chart:wall chart:style-name=\"ch8\"/>", -1);
    put(&body, "</chart:plot-area>", -1);
    if (local) local_table(&body, b, sr, ns, &cat, scat);
    put(&body, "</chart:chart>", -1);
    free(sr);
    put(&s, body.b, body.n);
    free(body.b);
    put(&s, "</office:chart></office:body></office:document-content>", -1);
    putf(&f->man,
        "<manifest:file-entry manifest:full-path=\"Object %d/\" manifest:version=\"1.3\" manifest:media-type=\"application/vnd.oasis.opendocument.chart\"/>",
        id);
    odf_xml(f, sfmt("Object %d/content.xml", id), &s);
}

// ---- tables -----------------------------------------------------------------------------------------
static void rules_out(struct odf *f, struct str *o, struct book *b, int sh,
    struct str *looks) {  // colours that depend on the value, as LibreOffice has them
    const struct ws *w = b->s[sh];
    if (!w->ncf) return;
    put(o, "<calcext:conditional-formats>", -1);
    for (int i = 0; i < w->ncf; i++) {
        const struct cond *q = &w->cf[i];
        char st[24];
        put(o, "<calcext:conditional-format calcext:target-range-address=\"", -1);
        place(o, b, sh, q->g);
        put(o, "\">", 2);
        if (q->kind == CF_SCALE)
            putf(o,
                "<calcext:color-scale><calcext:color-scale-entry calcext:value=\"0\" calcext:type=\"minimum\" calcext:color=\"#%06x\"/><calcext:color-scale-entry calcext:value=\"0\" calcext:type=\"maximum\" calcext:color=\"#%06x\"/></calcext:color-scale>",
                q->col & 0xFFFFFF, q->bg & 0xFFFFFF);
        else if (q->kind == CF_BARS)
            putf(o,
                "<calcext:data-bar calcext:positive-color=\"#%06x\" calcext:negative-color=\"#dc2626\"><calcext:formatting-entry calcext:value=\"0\" calcext:type=\"auto-minimum\"/><calcext:formatting-entry calcext:value=\"0\" calcext:type=\"auto-maximum\"/></calcext:data-bar>",
                q->bg & 0xFFFFFF);
        else {
            snprintf(st, sizeof(st), "Rule%d_%d", sh + 1, i + 1);
            putf(looks,
                "<style:style style:name=\"%s\" style:family=\"table-cell\" style:parent-style-name=\"Default\">", st);
            if (q->bg) putf(looks, "<style:table-cell-properties fo:background-color=\"#%06x\"/>", q->bg & 0xFFFFFF);
            if (q->col) putf(looks, "<style:text-properties fo:color=\"#%06x\"/>", q->col & 0xFFFFFF);
            put(looks, "</style:style>", -1);
            struct str t = { 0 };
            if (q->kind == CF_GREATER || q->kind == CF_LESS)
                putf(&t, "%s%s", q->kind == CF_GREATER ? ">" : "<", num_str(q->a));
            else if (q->kind == CF_BETWEEN) {
                putf(&t, "between(%s,", num_str(MIN(q->a, q->b)));
                putf(&t, "%s)", num_str(MAX(q->a, q->b)));
            } else if (q->kind == CF_EQUAL && *q->text) putf(&t, "=\"%s\"", q->text);
            else if (q->kind == CF_EQUAL) putf(&t, "=%s", num_str(q->a));
            else if (q->kind == CF_TEXT) putf(&t, "contains-text(\"%s\")", q->text);
            else if (q->kind == CF_DOUBLE) put(&t, "duplicate", -1);
            else putf(&t, "top-elements(%d)", CLAMP((int)q->a, 1, 1000));
            putf(o, "<calcext:condition calcext:apply-style-name=\"%s\" calcext:value=\"", st);
            safe(o, t.b);
            put(o, "\" calcext:base-cell-address=\"", -1);
            place(o, b, sh, (struct area){ q->g.r0, q->g.c0, q->g.r0, q->g.c0 });
            put(o, "\"/>", 3);
            free(t.b);
        }
        put(o, "</calcext:conditional-format>", -1);
    }
    put(o, "</calcext:conditional-formats>", -1);
    (void)f;
}

void odf_chart_out(struct odf *f, struct book *b, const struct chart *k, int id, u32 ink) {
    chart_out(f, b, k, id, true, ink);
}

static bool own_page(const struct wpage *g) {
    return g->fit || g->turn || g->paper || g->zoom || g->lines || g->mid || g->ml + g->mr + g->mt + g->mb > 0;
}

static void page_out(struct str *o, const struct wpage *g, const char *name) {
    const struct paper *p = &PAPERS[MIN(g->paper, 4)];
    bool side = g->turn == 2, set = g->ml + g->mr + g->mt + g->mb > 0;
    putf(o,
        "<style:page-layout style:name=\"%s\"><style:page-layout-properties fo:page-width=\"%.4gpt\" fo:page-height=\"%.4gpt\" style:print-orientation=\"%s\"",
        name, side ? p->h : p->w, side ? p->w : p->h, side ? "landscape" : "portrait");
    putf(o,
        " fo:margin-top=\"%.4gpt\" fo:margin-bottom=\"%.4gpt\" fo:margin-left=\"%.4gpt\" fo:margin-right=\"%.4gpt\"",
        set ? g->mt : 36, set ? g->mb : 36, set ? g->ml : 36, set ? g->mr : 36);
    if (g->fit) putf(o, " style:scale-to-X=\"1\" style:scale-to-Y=\"%d\"", g->fit == 2);
    else if (g->zoom) putf(o, " style:scale-to=\"%d%%\"", g->zoom);
    if (g->mid) put(o, " style:table-centering=\"horizontal\"", -1);
    putf(o, " style:print=\"%scharts drawings objects zero-values\"/></style:page-layout>", g->lines ? "grid " : "");
}

static void table_out(struct odf *f, struct book *b, int sh, int *nobj, struct str *looks) {
    struct ws *w = b->s[sh];
    struct str *o = &f->body;
    struct area u = area_used(w);
    for (int r = u.r1 + 1; r < w->nrow; r++)  // cells that only have a look
        if (w->row[r] && (w->row[r]->n || w->row[r]->h > 0)) u.r1 = r;
    for (int i = 0; i < w->njoin; i++) u.r1 = MAX(u.r1, w->join[i].r1);
    struct str t = { 0 };
    putf(&t, "<style:table-properties table:display=\"%s\"", w->hidden ? "false" : "true");
    if (w->tab) putf(&t, " table:tab-color=\"#%06x\"", w->tab & 0xFFFFFF);
    put(&t, "/>", 2);
    put(o, "<table:table table:name=\"", -1);
    safe(o, w->name);
    putf(o, "\" table:style-name=\"%s\">",
        odf_style(f, "ta", "table", NULL, t.b,
            own_page(&w->pg) ? sfmt("style:master-page-name=\"Page%d\"", sh + 1)
                             : "style:master-page-name=\"Default\""));
    free(t.b);
    int n = 0;
    for (int i = 0; i < w->nch; i++) n += w->ch[i]->sh >= 0;
    if (n) {
        put(o, "<table:shapes>", -1);
        for (int i = 0; i < w->nch; i++) {
            const struct chart *k = w->ch[i];
            if (k->sh < 0) continue;
            int id = ++*nobj;
            putf(o,
                "<draw:frame draw:z-index=\"%d\" svg:width=\"%.5gpt\" svg:height=\"%.5gpt\" svg:x=\"%.5gpt\" svg:y=\"%.5gpt\"><draw:object draw:notify-on-update-of-ranges=\"",
                i, k->w, k->h, k->x, k->y);
            place(o, b, k->sh, area_clip(b->s[k->sh], k->data));
            putf(o,
                "\" xlink:href=\"./Object %d\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>",
                id);
            chart_out(f, b, k, id, false, 0);
        }
        put(o, "</table:shapes>", -1);
    }
    for (int c = 0; c < MAXCOL;) {
        static const struct wcol none;
        const struct wcol *q = c < w->ncol ? &w->col[c] : &none;
        int e = c + 1;
        while (e < w->ncol && w->col[e].w == q->w && w->col[e].xf == q->xf && w->col[e].hidden == q->hidden) e++;
        if (c >= w->ncol) e = MAXCOL;
        putf(o, "<table:table-column table:style-name=\"%s\"",
            odf_style(f, "co", "table-column", NULL,
                sfmt("<style:table-column-properties fo:break-before=\"auto\" style:column-width=\"%.4gpt\"/>",
                    q->w > 0 ? q->w : w->dw),
                NULL));
        if (e - c > 1) putf(o, " table:number-columns-repeated=\"%d\"", e - c);
        if (q->hidden) put(o, " table:visibility=\"collapse\"", -1);
        if (q->xf) putf(o, " table:default-cell-style-name=\"ce%d\"/>", q->xf);
        else put(o, " table:default-cell-style-name=\"Default\"/>", -1);
        c = e;
    }
    pos_ready(b, sh);
    for (int r = 0; r <= u.r1;) {
        const struct wrow *q = r < w->nrow ? w->row[r] : NULL;
        bool blank = !q || !(q->n || q->h || q->xf || q->hidden || q->filtered);
        int e = r + 1;
        if (blank)  // rows without anything
            while (e <= u.r1 &&
                (e >= w->nrow || !w->row[e] ||
                    !(w->row[e]->n || w->row[e]->h || w->row[e]->xf || w->row[e]->hidden || w->row[e]->filtered))) {
                bool in = false;
                for (int i = 0; i < w->njoin && !in; i++) in = w->join[i].r0 <= e && w->join[i].r1 >= e;
                if (in) break;
                e++;
            }
        for (int i = 0; i < w->njoin; i++)
            if (w->join[i].r0 <= r && w->join[i].r1 >= r) e = r + 1;
        float h = q && q->h > 0 ? q->h : blank ? w->dh : MAX(w->dh, text_height(b, sh, r));
        putf(o, "<table:table-row table:style-name=\"%s\"",
            odf_style(f, "ro", "table-row", NULL,
                sfmt(
                    "<style:table-row-properties style:row-height=\"%.4gpt\" fo:break-before=\"auto\" style:use-optimal-row-height=\"%s\"/>",
                    h, q && q->h > 0 ? "false" : "true"),
                NULL));
        if (e - r > 1) putf(o, " table:number-rows-repeated=\"%d\"", e - r);
        if (q && q->xf) putf(o, " table:default-cell-style-name=\"ce%d\"", q->xf);
        if (q && (q->hidden || q->filtered)) putf(o, " table:visibility=\"%s\"", q->filtered ? "filter" : "collapse");
        put(o, ">", 1);
        int last = u.c1, c = 0, i = 0;
        for (int j = 0; j < w->njoin; j++)
            if (w->join[j].r0 <= r && w->join[j].r1 >= r) last = MAX(last, w->join[j].c1);
        if (q && q->n) last = MAX(last, q->c[q->n - 1].col);
        while (c <= MAX(last, 0)) {
            const struct area *j = join_at(w, r, c);
            const struct wcell *k = NULL;
            while (q && i < q->n && q->c[i].col < c) i++;
            if (q && i < q->n && q->c[i].col == c) k = &q->c[i];
            if (j && (j->r0 != r || j->c0 != c)) {
                put(o, "<table:covered-table-cell", -1);
                if (k && k->xf) putf(o, " table:style-name=\"ce%d\"", k->xf);
                put(o, "/>", 2);
                c++;
                continue;
            }
            if (!k && !j) {  // up to the next cell
                int z = q && i < q->n ? q->c[i].col : last + 1;
                for (int m = 0; m < w->njoin; m++)
                    if (w->join[m].r0 <= r && w->join[m].r1 >= r && w->join[m].c0 > c) z = MIN(z, w->join[m].c0);
                z = MAX(z, c + 1);
                put(o, "<table:table-cell", -1);
                if (z - c > 1) putf(o, " table:number-columns-repeated=\"%d\"", z - c);
                put(o, "/>", 2);
                c = z;
                continue;
            }
            put(o, "<table:table-cell", -1);
            if (k && k->xf) putf(o, " table:style-name=\"ce%d\"", k->xf);
            else if (k && ((q && q->xf) || (c < w->ncol && w->col[c].xf))) put(o, " table:style-name=\"ce0\"", -1);
            if (j)
                putf(o, " table:number-columns-spanned=\"%d\" table:number-rows-spanned=\"%d\"", j->c1 - j->c0 + 1,
                    j->r1 - j->r0 + 1);
            if (k) cell_out(o, b, sh, r, k);
            else put(o, "/>", 2);
            c++;
        }
        put(o, "</table:table-row>", -1);
        r = e;
    }
    if (u.r1 < 0) put(o, "<table:table-row><table:table-cell/></table:table-row>", -1);
    rules_out(f, o, b, sh, looks);
    put(o, "</table:table>", -1);
}

static void view_out(struct odf *f, struct book *b) {  // settings.xml: rows and columns that stay, lines, zoom
    struct str s = { 0 };
    odf_head(&s, "document-settings");
#define ITEM(N, T, F, ...) \
    putf(&s, "<config:config-item config:name=\"" N "\" config:type=\"" T "\">" F "</config:config-item>", __VA_ARGS__)
    put(&s,
        "<office:settings><config:config-item-set config:name=\"ooo:view-settings\"><config:config-item-map-indexed config:name=\"Views\"><config:config-item-map-entry>",
        -1);
    ITEM("ViewId", "string", "%s", "view1");
    put(&s, "<config:config-item-map-named config:name=\"Tables\">", -1);
    for (int i = 0; i < b->ns; i++) {
        const struct ws *w = b->s[i];
        put(&s, "<config:config-item-map-entry config:name=\"", -1);
        safe(&s, w->name);
        put(&s, "\">", 2);
        ITEM("CursorPositionX", "int", "%d", w->cc);
        ITEM("CursorPositionY", "int", "%d", w->cr);
        ITEM("HorizontalSplitMode", "short", "%d", w->fc ? 2 : 0);
        ITEM("VerticalSplitMode", "short", "%d", w->fr ? 2 : 0);
        ITEM("HorizontalSplitPosition", "int", "%d", w->fc);
        ITEM("VerticalSplitPosition", "int", "%d", w->fr);
        ITEM("ActiveSplitRange", "short", "%d", w->fr && w->fc ? 3 : w->fc ? 1 : 2);
        ITEM("PositionLeft", "int", "%d", 0);
        ITEM("PositionRight", "int", "%d", w->fc);
        ITEM("PositionTop", "int", "%d", 0);
        ITEM("PositionBottom", "int", "%d", w->fr);
        ITEM("ZoomValue", "int", "%d", (int)(w->zoom * 100 + 0.5f));
        ITEM("ShowGrid", "boolean", "%s", w->nolines ? "false" : "true");
        put(&s, "</config:config-item-map-entry>", -1);
    }
    put(&s, "</config:config-item-map-named><config:config-item config:name=\"ActiveTable\" config:type=\"string\">",
        -1);
    safe(&s, b->s[b->cur]->name);
    put(&s,
        "</config:config-item></config:config-item-map-entry></config:config-item-map-indexed></config:config-item-set></office:settings></office:document-settings>",
        -1);
#undef ITEM
    odf_xml(f, "settings.xml", &s);
}

int ods_save(struct book *b, const char *path) {
    struct odf f;
    odf_open(&f, "application/vnd.oasis.opendocument.spreadsheet");
    struct str s = { 0 }, looks = { 0 }, cells = { 0 };
    put(&looks, "", 0);
    put(&cells, "", 0);
    int nobj = 0;
    for (int i = 0; i < b->ns; i++) table_out(&f, b, i, &nobj, &looks);
    if (b->nnm) {
        put(&f.body, "<table:named-expressions>", -1);
        for (int i = 0; i < b->nnm; i++) {
            const struct bname *n = &b->nm[i];
            struct tok t;
            int e = fm_tok(n->f->src, 0, &t);
            bool range = t.t == TK_REF && t.shn && !n->f->src[e];
            put(&f.body, range ? "<table:named-range table:name=\"" : "<table:named-expression table:name=\"", -1);
            safe(&f.body, n->name);
            put(&f.body, "\" table:base-cell-address=\"$", -1);
            place(&f.body, b, 0, (struct area){ 0 });
            struct str q = { 0 };
            src_out(&q, n->f->src);
            if (range) {  // of:=[$Table.A1:.B2] without the brackets
                q.b[q.n - 1] = 0;
                putf(&f.body, "\" table:cell-range-address=\"%s\"/>", q.b + 5);
            } else putf(&f.body, "\" table:expression=\"%s\"/>", q.b);
            free(q.b);
        }
        put(&f.body, "</table:named-expressions>", -1);
    }
    bool any = false;
    for (int i = 0; i < b->ns; i++)
        if (b->s[i]->filtering) {
            if (!any) put(&f.body, "<table:database-ranges>", -1);
            any = true;
            struct area g = b->s[i]->filter;
            g.r1 = MAX(g.r0, MIN(g.r1, b->s[i]->nrow - 1));
            putf(&f.body, "<table:database-range table:name=\"__Anonymous_Sheet_DB__%d\" table:target-range-address=\"",
                i);
            place(&f.body, b, i, g);
            put(&f.body, "\" table:display-filter-buttons=\"true\"/>", -1);
        }
    if (any) put(&f.body, "</table:database-ranges>", -1);
    // looks of cells; only number formats that are in use
    u8 *used = calloc(b->nfmt + 1, 1);
    for (int i = 0; i < b->nxf; i++) used[b->xf[i].fmt] = 1;
    for (int i = 1; i < b->nfmt; i++)
        if (used[i] && *b->fmt[i] && strcasecmp(b->fmt[i], "General")) format_out(&cells, i + 100, b->fmt[i]);
    free(used);
    for (int i = 0; i < b->nxf; i++) look_out(&f, b, &cells, sfmt("ce%d", i), &b->xf[i], false);
    odf_head(&s, "document-content");
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls><office:automatic-styles>", f.fonts.b);
    put(&s, f.sty.b, f.sty.n);
    put(&s, cells.b, cells.n);
    put(&s, "</office:automatic-styles><office:body><office:spreadsheet>", -1);
    put(&s, f.body.b, f.body.n);
    free(f.body.b);
    f.body = (struct str){ 0 };
    put(&s, "</office:spreadsheet></office:body></office:document-content>", -1);
    odf_xml(&f, "content.xml", &s);
    odf_head(&s, "document-styles");
    struct xf base = b->xf[0];
    base.fmt = 0;
    struct str d = { 0 };
    look_out(&f, b, &d, "Default", &base, true);
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls><office:styles>", f.fonts.b);
    put(&s, d.b, d.n);
    put(&s, looks.b, looks.n);
    put(&s, "</office:styles><office:automatic-styles>", -1);
    page_out(&s, &(struct wpage){ 0 }, "pm1");
    for (int i = 0; i < b->ns; i++)
        if (own_page(&b->s[i]->pg)) page_out(&s, &b->s[i]->pg, sfmt("pm%d", i + 2));
    put(&s,
        "</office:automatic-styles><office:master-styles><style:master-page style:name=\"Default\" style:page-layout-name=\"pm1\"/>",
        -1);
    for (int i = 0; i < b->ns; i++)
        if (own_page(&b->s[i]->pg))
            putf(&s, "<style:master-page style:name=\"Page%d\" style:page-layout-name=\"pm%d\"/>", i + 1, i + 2);
    put(&s, "</office:master-styles></office:document-styles>", -1);
    free(d.b);
    free(looks.b);
    free(cells.b);
    odf_xml(&f, "styles.xml", &s);
    view_out(&f, b);
    odf_meta(&f, "", "");
    return odf_save(&f, path);
}

// ---- reading what sheetfmt.c leaves out ---------------------------------------------------------
static bool one_table;  // names of tables do not matter
static bool range_in(
    struct book *b, const char *s, int *sh, struct area *g) {  // Table1.$A$1:Table1.B5, $'My table'.A1:.B5
    char cell[64];
    int n = 0;
    bool have = false;
    if (!s) return false;
    while (*s == ' ') s++;
    for (int part = 0; *s && part < 2; part++) {
        char name[140];
        int l = 0;
        if (*s == '$') s++;
        if (*s == '\'') {
            for (s++; *s && !(*s == '\'' && s[1] != '\''); s++) {
                if (*s == '\'') s++;
                if (l < 138) name[l++] = *s;
            }
            if (*s) s++;
        } else
            while (*s && *s != '.' && *s != ':' && *s != ' ')
                if (l < 138) name[l++] = *s++;
                else s++;
        name[l] = 0;
        if (*s != '.') return false;
        s++;
        if (!part || l) {
            int k = one_table ? 0 : l ? ws_find(b, name, -1) : *sh;
            if (k < 0 || (part && k != *sh)) return false;
            *sh = k;
        }
        if (part && n < 60) cell[n++] = ':';
        while (*s && *s != ':' && *s != ' ') {
            if (*s != '$' && n < 60) cell[n++] = *s;
            s++;
        }
        have = true;
        if (*s != ':') break;
        s++;
    }
    cell[n] = 0;
    return have && area_parse(cell, g);
}

static void line_in(const struct xn *n, char *o, int size) {
    struct str s = { 0 };
    for (struct xn *p = xk(n, "p"); p; p = xnext(p)) {
        if (s.n) put(&s, " ", 1);
        xtext(p, &s);
    }
    snprintf(o, size, "%s", s.b ? s.b : "");
    free(s.b);
}

static void local_rows(struct book *b, const struct xn *t, int *row) {  // the table that a chart carries with it
    for (struct xn *k = t ? t->kid : NULL; k; k = k->next) {
        if (!k->name) continue;
        if (!strcmp(k->name, "table-header-rows") || !strcmp(k->name, "table-rows")) local_rows(b, k, row);
        if (strcmp(k->name, "table-row") || *row > 5000) continue;
        int c = 0;
        for (struct xn *q = xk(k, "table-cell"); q && c < 200; q = xnext(q)) {
            const char *ty = xa(q, "value-type");
            struct str s = { 0 };
            for (struct xn *p = xk(q, "p"); p; p = xnext(p)) {
                if (s.n) put(&s, " ", 1);
                xtext(p, &s);
            }
            for (int n = CLAMP((int)xnum(q, "number-columns-repeated", 1), 1, 200); n > 0 && c < 200; n--, c++) {
                double v = xnum(q, "value", NAN);
                if (ty && strcmp(ty, "string") && isfinite(v))
                    cell_set(own_ws(b, 0), *row, c, (struct val){ .t = V_NUM, .n = v });
                else if (s.n && !(ty && strcmp(ty, "string"))) {
                    struct sstr *w = ss_new(s.b, s.n);
                    cell_set(own_ws(b, 0), *row, c, (struct val){ .t = V_TEXT, .s = w->s });
                    ss_free(w);
                }
            }
            free(s.b);
        }
        ++*row;
    }
}

struct chart *odf_chart(
    struct book *b, struct zipf *z, const struct xn *frame) {  // of a text or a slide, with its data
    one_table = true;
    struct chart *k = ods_chart(b, z, 0, frame);
    one_table = false;
    if (k) bk_ready(b);
    return k;
}

struct chart *ods_chart(struct book *b, struct zipf *z, int sh,
    const struct xn *frame) {  // NULL: no chart, or one that has its data elsewhere
    const char *h = xa(xk(frame, "object"), "href");
    if (!h) return NULL;
    if (!strncmp(h, "./", 2)) h += 2;
    struct xml *t = zip_xml(z, sfmt("%s/content.xml", h));
    struct xn *root = t ? xk(t->root, "document-content") : NULL, *c = xk(root, "body/chart/chart"),
              *pa = xk(c, "plot-area");
    static const struct {
        const char *n;
        int k;
    } CLASS[] = { { "chart:bar", CH_COLUMN }, { "chart:line", CH_LINE }, { "chart:area", CH_AREA },
        { "chart:circle", CH_PIE }, { "chart:ring", CH_DONUT }, { "chart:scatter", CH_SCATTER } };
    const char *cl = xa(c, "class");
    struct chart *k = NULL;
    int kind = -1, at = sh, q;
    u32 lined = 0;
    for (int i = 0; cl && i < LEN(CLASS); i++)
        if (!strcmp(CLASS[i].n, cl)) kind = CLASS[i].k;
    int ns = 0, rows = 0;
    for (struct xn *s = xk(pa, "series"); s; s = xnext(s)) ns++;
    if (one_table) local_rows(b, xk(c, "table"), &rows);
    if (kind >= 0 && ns) {
        struct cset *set = cset_new(MIN(ns, 200));
        ns = 0;
        for (struct xn *s = xk(pa, "series"); s && ns < set->n; s = xnext(s)) {
            struct cser *e = &set->s[ns];
            struct area a;
            const char *l = xa(s, "label-string"), *own = xa(s, "class");
            q = at;
            if (!range_in(b, xa(s, "values-cell-range-address"), &q, &a)) continue;
            e->at[CR_VAL] = (struct cref){ q, a };
            q = at;
            if (range_in(b, xa(s, "label-cell-address"), &q, &a)) e->at[CR_NAME] = (struct cref){ q, a };
            else if (l) {
                int n = strlen(l);
                bool m = n > 1 && *l == '"' && l[n - 1] == '"';
                snprintf(e->name, sizeof(e->name), "%.*s", n - 2 * m, l + m);
            }
            q = at;
            if (kind == CH_SCATTER)
                e->at[CR_X] = range_in(b, xa(xk(s, "domain"), "cell-range-address"), &q, &a) ? (struct cref){ q, a }
                                                                                             : set->s[0].at[CR_X];
            if (own && !strcmp(own, "chart:line") && kind != CH_LINE && ns < 32) lined |= 1u << ns;
            ns++;
        }
        if (!(set->n = ns)) {
            cset_drop(set);
            goto done;
        }
        for (struct xn *x = xk(pa, "axis"); x && kind != CH_SCATTER; x = xnext(x)) {
            struct area a;
            q = at;
            if (range_in(b, xa(xk(x, "categories"), "cell-range-address"), &q, &a)) set->cat = (struct cref){ q, a };
        }
        k = calloc(1, sizeof(*k));
        k->ref = 1;
        k->kind = kind;
        k->lined = lined;
        k->set = set;
        chart_fit(b, k);
        k->legend = xk(c, "legend");
        line_in(xk(c, "title"), k->title, sizeof(k->title));
        for (struct xn *x = xk(pa, "axis"); x; x = xnext(x)) {
            const char *d = xa(x, "dimension");
            if (d && *d == 'x') line_in(xk(x, "title"), k->xt, sizeof(k->xt));
            if (d && *d == 'y') line_in(xk(x, "title"), k->yt, sizeof(k->yt));
        }
        const char *ps = xa(pa, "style-name"), *ss = xa(xk(pa, "series"), "style-name"), *v;
        bool rounds = kind == CH_PIE || kind == CH_DONUT;
        color col[8] = { 0 };
        for (struct xn *s = xk(root, "automatic-styles/style"); s; s = xnext(s)) {
            const char *n = xa(s, "name");
            struct xn *p = xk(s, "chart-properties");
            if (n && ps && !strcmp(n, ps)) {
                if (kind == CH_COLUMN && (v = xa(p, "vertical")) && *v == 't') k->kind = CH_BAR;
                if ((v = xa(p, "stacked")) && *v == 't') k->stacked = true;
                if ((v = xa(p, "percentage")) && *v == 't') k->stacked = true;
                if ((v = xa(p, "data-label-number")) && strcmp(v, "none")) k->labels = true;
                if ((v = xa(p, "interpolation")) && strncmp(v, "linear", 6)) k->smooth = true;
            }
            if (n && ss && !strcmp(n, ss) && (v = xa(p, "data-label-number")) && strcmp(v, "none")) k->labels = true;
            int i = 0;
            for (struct xn *e = rounds ? xk(pa, "series/data-point") : xk(pa, "series"); e && i < 8;
                e = xnext(e), i++) {
                const char *z = xa(e, "style-name");
                if (!n || !z || strcmp(n, z)) continue;
                v = xa(xk(s, "graphic-properties"), kind == CH_LINE || lined >> i & 1 ? "stroke-color" : "fill-color");
                if (v) col[i] = RGB(strtoul(v + (*v == '#'), NULL, 16) & 0xFFFFFF);
            }
        }
        chart_colours(k, col);
        k->w = clampf(odf_len(xa(frame, "width"), 360), 40, 3000);
        k->h = clampf(odf_len(xa(frame, "height"), 220), 40, 3000);
        k->x = MAX(0, odf_len(xa(frame, "x"), 0));
        k->y = MAX(0, odf_len(xa(frame, "y"), 0));
    }

done:
    xml_free(t);
    return k;
}

void ods_view(struct book *b, struct zipf *z) {  // the rows and columns that stay, the lines, the zoom
    struct xml *t = zip_xml(z, "settings.xml");
    struct xn *s = t ? xk(t->root, "document-settings/settings/config-item-set") : NULL;
    for (; s; s = xnext(s)) {
        struct xn *v = xk(s, "config-item-map-indexed/config-item-map-entry");
        for (struct xn *e = xk(v, "config-item-map-named/config-item-map-entry"); e; e = xnext(e)) {
            int sh = xa(e, "name") ? ws_find(b, xa(e, "name"), -1) : -1;
            if (sh < 0) continue;
            struct ws *w = b->s[sh];
            int mode[2] = { 0 }, pos[2] = { 0 };
            for (struct xn *i = xk(e, "config-item"); i; i = xnext(i)) {
                const char *n = xa(i, "name"), *x = i->kid && i->kid->text ? i->kid->text : "";
                if (!n) continue;
                if (!strcmp(n, "HorizontalSplitMode")) mode[0] = atoi(x);
                if (!strcmp(n, "VerticalSplitMode")) mode[1] = atoi(x);
                if (!strcmp(n, "HorizontalSplitPosition")) pos[0] = atoi(x);
                if (!strcmp(n, "VerticalSplitPosition")) pos[1] = atoi(x);
                if (!strcmp(n, "ZoomValue") && atoi(x) > 0) w->zoom = clampf(atoi(x) / 100.0f, 0.4f, 3);
                if (!strcmp(n, "ShowGrid")) w->nolines = *x == 'f';
            }
            if (mode[0] == 2) w->fc = CLAMP(pos[0], 0, 50);
            if (mode[1] == 2) w->fr = CLAMP(pos[1], 0, 200);
        }
        for (struct xn *i = xk(v, "config-item"); i; i = xnext(i))
            if (xa(i, "name") && !strcmp(xa(i, "name"), "ActiveTable") && i->kid && i->kid->text) {
                int sh = ws_find(b, i->kid->text, -1);
                if (sh >= 0) b->cur = sh;
            }
    }
    xml_free(t);
}
