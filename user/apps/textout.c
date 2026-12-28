// SPDX-License-Identifier: GPL-3.0-or-later
// Text documents as RTF and as e-books (EPUB 3), and reading e-books.
#include "convert.h"

static u32 rgb6(color c) { return c == RGB(0x000001) ? 0 : c & 0xFFFFFF; }

// ---- RTF ----------------------------------------------------------------------------------------
struct rtfw {
    struct rdoc *d;
    struct str o;
    FILE *f;
    color col[256];
    int nc;
    bool bad, band;  // band: writes a header or footer
};
enum {
    NUMS = 20
};  // \\ls: 1 bullets, 2 empty and 3 ticked boxes, 4.. bullets with other signs, from NUMS + 1 numbered lists

static void flush(struct rtfw *x, bool all) {
    if (x->o.n < 1 << 16 && !all) return;
    if (x->o.n && fwrite(x->o.b, 1, x->o.n, x->f) != x->o.n) x->bad = true;
    x->o.n = 0;
}

static int col_no(struct rtfw *x, color c) {
    if (!c) return 0;
    u32 v = rgb6(c);
    for (int i = 0; i < x->nc; i++)
        if (rgb6(x->col[i]) == v) return i + 1;
    if (x->nc == LEN(x->col)) return 0;
    x->col[x->nc++] = c;
    return x->nc;
}

static void words(struct str *o, const char *s, int n) {
    u32 c;
    for (int i = 0, l; i < n; i += MAX(l, 1)) {
        l = utf8_get(s + i, &c);
        // LibreOffice puts a narrow space in front of every space of a row of them, unless they are in groups
        if (c == ' ' && i && s[i - 1] == ' ') put(o, "{ }", 3);
        else if (c == '\\' || c == '{' || c == '}') {
            put(o, "\\", 1);
            put(o, s + i, 1);
        } else if (c == '\t') put(o, "\\tab ", 5);
        else if (c == '\v' || c == '\n') put(o, "\\line ", 6);
        else if (c == 0xA0) put(o, "\\~", 2);
        else if (c < 32) continue;
        else if (c < 128) put(o, s + i, 1);
        else if (c < 0x10000) putf(o, "\\u%d?", (int)(int16_t)c);
        else
            putf(o, "\\u%d?\\u%d?", (int)(int16_t)(0xD800 + ((c - 0x10000) >> 10)),
                (int)(int16_t)(0xDC00 + ((c - 0x10000) & 0x3FF)));
    }
}

static void letters(struct rtfw *x, struct cattr a) {
    struct str *o = &x->o;
    putf(o, "\\f%d\\fs%d", a.font, a.size);
    if (a.fl & C_BOLD) put(o, "\\b", 2);
    if (a.fl & C_ITALIC) put(o, "\\i", 2);
    if (a.fl & C_UNDER) put(o, "\\ul", 3);
    if (a.fl & C_STRIKE) put(o, "\\strike", 7);
    if (a.fl & C_SUPER) put(o, "\\super", 6);
    if (a.fl & C_SUB) put(o, "\\sub", 4);
    if (a.col) putf(o, "\\cf%d", col_no(x, a.col));
    if (a.hi) putf(o, "\\highlight%d\\chcbpat%d", col_no(x, a.hi), col_no(x, a.hi));
}

static void shape(struct rtfw *x, const struct pattr *a) {
    struct str *o = &x->o;
    static const char *const Q[] = { "\\ql", "\\qc", "\\qr", "\\qj" };
    putf(o, "%s\\sb%.0f\\sa%.0f", Q[a->align & 3], a->before * 20, a->after * 20);
    if (a->fix) putf(o, "\\sl%.0f\\slmult0", -a->fix * 20);
    else putf(o, "\\sl%.0f\\slmult1", (a->line > 0 ? a->line : 1) * 240);
    if (a->keep & KP_NEXT) put(o, "\\keepn", -1);
    if (a->keep & KP_LINES) put(o, "\\keep", -1);
    put(o, a->keep & KP_LONE ? "\\nowidctlpar" : "\\widctlpar", -1);
    for (int i = 0; i < 4; i++)
        if (a->edge & 1 << i && !a->rule) {
            putf(o, "\\brdr%c\\brdrs\\brdrw%d\\brsp%d", "tblr"[i], a->ewide * 5, a->eroom * 20);
            if (a->ecol) putf(o, "\\brdrcf%d", col_no(x, a->ecol));
        }
    if (!a->list && (a->left || a->right || a->first))
        putf(o, "\\li%.0f\\ri%.0f\\fi%.0f", a->left * 20, a->right * 20, a->first * 20);
    if (a->shade && !a->tbl) putf(o, "\\cbpat%d", col_no(x, a->shade));
    static const char *const H[] = { "", "\\tqc", "\\tqr", "\\tqdec" },
                             *const L[] = { "", "\\tldot", "\\tlul", "\\tlhyph" };
    for (int i = 0; i < RD_TABS && a->tab[i]; i++)
        putf(o, "%s%s\\tx%.0f", H[TAB_HOW(a->tab[i])], L[TAB_LEAD(a->tab[i])], TAB_AT(a->tab[i]) * 20);
}

static void picture(struct rtfw *x, const struct rpic *k) {
    int w = 1, h = 1;
    image_size(k->data, k->n, &w, &h);
    size_t n = k->n;
    const u8 *b = k->data;
    u8 *own = NULL;
    bool jpg = n > 3 && b[0] == 0xFF && b[1] == 0xD8, png = n > 8 && !memcmp(b, "\x89PNG", 4);
    if (!jpg && !png) {
        if (!(own = pic_png(b, n, &n))) return;
        b = own;
    }
    putf(&x->o, "{\\pict\\%s\\picw%d\\pich%d\\picwgoal%.0f\\pichgoal%.0f\n", jpg ? "jpegblip" : "pngblip", w, h,
        k->w * 20, k->h * 20);
    static const char H[] = "0123456789abcdef";
    char line[131];
    for (size_t i = 0; i < n;) {
        int l = 0;
        for (; i < n && l < 128; i++) line[l++] = H[b[i] >> 4], line[l++] = H[b[i] & 15];
        line[l++] = '\n';
        put(&x->o, line, l);
        flush(x, false);
    }
    put(&x->o, "}", 1);
    free(own);
}

static const struct {
    const char *n, *f;
} BAND_F[] = { { "{pages}", "NUMPAGES" }, { "{page}", "PAGE" }, { "{title}", "TITLE" }, { "{date}", "DATE" } };

static void runs(struct rtfw *x, const struct para *p) {
    struct rdoc *d = x->d;
    struct str *o = &x->o;
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        const char *s = p->s + at;
        int n = p->r[r].n;
        at += n;
        if (!n) continue;
        if (a.pic && a.pic <= d->npic) {
            for (int i = 0; i + 3 <= n; i += 3) picture(x, &d->pic[a.pic - 1]);
            continue;
        }
        bool link = a.link && a.link <= d->nlink;
        if (link && (!r || p->r[r - 1].a.link != a.link)) {
            put(o, "{\\field{\\*\\fldinst HYPERLINK \"", -1);
            words(o, d->link[a.link - 1], strlen(d->link[a.link - 1]));
            put(o, "\"}{\\fldrslt ", -1);
        }
        put(o, "{", 1);
        letters(x, a);
        put(o, " ", 1);
        int from = 0;
        for (int i = 0; x->band && i < n; i++)
            for (int k = 0; k < LEN(BAND_F) && s[i] == '{'; k++) {
                int l = strlen(BAND_F[k].n);
                if (n - i < l || memcmp(s + i, BAND_F[k].n, l)) continue;
                words(o, s + from, i - from);
                putf(o, "{\\field{\\*\\fldinst %s}{\\fldrslt 1}}", BAND_F[k].f);
                from = i + l, i += l - 1;
                break;
            }
        words(o, s + from, n - from);
        put(o, "}", 1);
        if (link && (r + 1 == p->nr || p->r[r + 1].a.link != a.link)) put(o, "}}", 2);
        flush(x, false);
    }
}

static void para(struct rtfw *x, int i, bool cell, bool last) {  // cell: in a table; last: of its cell
    struct rdoc *d = x->d;
    struct para *p = d->p[i];
    struct str *o = &x->o;
    struct pattr a = p->a;
    if (!d->office && a.list && i + 1 < d->np && d->p[i + 1]->a.list) a.after = MIN(a.after, 3);
    if (x->band && a.list == LS_NUMBER) a.list = 0;
    put(o, "\\pard\\plain", -1);
    if (cell) put(o, "\\intbl", -1);
    if (a.style < S_FIXED) putf(o, "\\s%d", a.style);
    if (d->st[a.style].outline) putf(o, "\\keepn\\outlinelevel%d", d->st[a.style].outline - 1);
    if (a.page_break && !cell) put(o, "\\pagebb", -1);
    shape(x, &a);
    if (a.rule) putf(o, "\\brdrb\\brdrs\\brdrw10\\brsp20\\brdrcf%d", col_no(x, RGB(0xA0A6B2)));
    if (a.list) {
        bool head = p->mw > 0;
        int ls = a.list == LS_NUMBER ? NUMS + p->lid
            : a.list == LS_CHECK     ? 2 + a.checked
            : a.mark & 15            ? 3 + (a.mark & 15)
                                     : 1,
            lv = head && !a.lst ? d->st[a.style].outline - 1 : a.level;
        put(o, "{\\listtext\\pard\\plain ", -1);
        words(o, p->mark, strlen(p->mark));
        putf(o, "%s}\\ls%d\\ilvl%d", head ? " " : "\\tab", ls, lv);
        if (head) put(o, "\\fi0\\li0", -1);
        else if (a.hang > 0) putf(o, "\\fi%.0f\\li%.0f", -a.hang * 20, a.left * 20);
        else putf(o, "\\fi-400\\li%d", 400 * (a.level + 1));
    }
    letters(x, p->n ? d->st[a.style].c : p->r[0].a);
    put(o, " ", 1);
    runs(x, p);
    put(o, cell && last ? "\\cell\n" : "\\par\n", -1);
    flush(x, false);
}

static int table(struct rtfw *x, int i) {
    struct rdoc *d = x->d;
    struct str *o = &x->o;
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id), none = { .ncol = 1, .w = { 200 } };
    if (!t) t = &none;
    int grey = col_no(x, t->grid ? t->grid : RGB(0xB0B5C0));
    while (i < d->np && d->p[i]->a.tbl == id) {
        int row = d->p[i]->a.row, e = i, at = 0;
        while (e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row) e++;
        putf(o,
            "\\trowd\\trgaph%.0f\\trpaddl%.0f\\trpaddr%.0f\\trpaddfl3\\trpaddfr3\\trpaddt%.0f\\trpaddb%.0f\\trpaddft3\\trpaddfb3%s",
            t->side * 20, t->side * 20, t->side * 20, t->pad * 20, t->pad * 20, d->p[i]->a.head ? "\\trhdr" : "");
        if (d->p[i]->a.high) putf(o, "\\trrh%d", d->p[i]->a.high * 10);
        float right = t->at ? 0 : t->left;
        if (t->at) put(o, t->at == A_CENTER ? "\\trqc" : "\\trqr", -1);
        else if (right) putf(o, "\\trleft%.0f\\tblind%.0f\\tblindtype3", right * 20, (right + t->side) * 20);
        for (int k = i; k < e;) {
            struct pattr a = d->p[k]->a;
            int n = k;
            while (n < e && d->p[n]->a.col == a.col) n++;
            for (; at < a.col; at++) putf(o, "\\cellx%.0f", (right += t->w[at]) * 20);  // cells that are missing
            bool below = false;
            for (int q = e; q < d->np && d->p[q]->a.tbl == id && d->p[q]->a.row == row + 1; q++)
                below |= d->p[q]->a.col == a.col && d->p[q]->a.vjoin;
            if (a.vjoin) put(o, "\\clvmrg", -1);
            else if (below) put(o, "\\clvmgf", -1);
            if (t->lines)
                for (int s = 0; s < 4; s++) putf(o, "\\clbrdr%c\\brdrs\\brdrw5\\brdrcf%d", "tlbr"[s], grey);
            if (a.shade) putf(o, "\\clcbpat%d", col_no(x, a.shade));
            if (a.va) put(o, a.va == VC_MIDDLE ? "\\clvertalc" : "\\clvertalb", -1);
            for (int c = 0; c < MAX(1, a.span) && at < t->ncol; c++) right += t->w[at++];
            putf(o, "\\cellx%.0f", right * 20);
            k = n;
        }
        put(o, "\n", 1);
        at = 0;
        for (int k = i; k < e;) {
            struct pattr a = d->p[k]->a;
            int n = k;
            while (n < e && d->p[n]->a.col == a.col) n++;
            for (; at < a.col; at++) put(o, "\\pard\\plain\\intbl\\cell\n", -1);
            for (int q = k; q < n; q++) para(x, q, true, q + 1 == n);
            at = a.col + MAX(1, a.span);
            k = n;
        }
        put(o, "\\row\n", -1);
        i = e;
    }
    put(o, "\\pard\\plain", -1);
    return i;
}

static void band(struct rtfw *x, const char *t, bool head) {
    struct rdoc *d = x->d;
    struct str *o = &x->o;
    float w = d->pw - d->ml - d->mr;
    putf(o, "{\\%s\\pard\\plain\\tqc\\tx%.0f\\tqr\\tx%.0f\\fs18\\cf%d ", head ? "header" : "footer", w * 10, w * 20,
        col_no(x, RGB(0x667085)));
    while (*t) {
        if (*t == '|') {
            put(o, "\\tab ", -1);
            t++;
            continue;
        }
        int i = 0;
        while (i < LEN(BAND_F) && strncmp(t, BAND_F[i].n, strlen(BAND_F[i].n))) i++;
        if (i < LEN(BAND_F)) {
            putf(o, "{\\field{\\*\\fldinst %s}{\\fldrslt 1}}", BAND_F[i].f);
            t += strlen(BAND_F[i].n);
            continue;
        }
        int n = 1;
        while (t[n] && t[n] != '|' && t[n] != '{') n++;
        words(o, t, n);
        t += n;
    }
    put(o, "\\par}\n", -1);
}

int rtf_save(struct rdoc *d, const char *path) {
    struct rtfw *x = calloc(1, sizeof(*x));
    char part[PATH_MAX];
    snprintf(part, sizeof(part), "%s.%d.part", path, getpid());
    x->d = d;
    if (!(x->f = fopen(part, "w"))) {
        free(x);
        return -1;
    }
    if (d->stale) rd_layout(d);
    struct str *o = &x->o;
    // all colours first, their table is in front
    for (int i = 0; i < d->nst; i++) col_no(x, d->st[i].c.col), col_no(x, d->st[i].p.shade);
    col_no(x, RGB(0xB0B5C0));
    col_no(x, RGB(0xA0A6B2));
    col_no(x, RGB(0x667085));
    for (int i = 0; i < d->ntb; i++) col_no(x, d->tb[i].grid);
    for (int k = -1; k < 4; k++)
        for (int i = 0; i < (k < 0 ? d->np : d->band[k].np); i++) {
            struct para *p = k < 0 ? d->p[i] : d->band[k].p[i];
            col_no(x, p->a.shade);
            if (p->a.edge) col_no(x, p->a.ecol);
            for (int r = 0; r < p->nr; r++) col_no(x, p->r[r].a.col), col_no(x, p->r[r].a.hi);
        }
    put(o, "{\\rtf1\\ansi\\ansicpg1252\\uc1\\deff0\n{\\fonttbl", -1);
    for (int i = 0; i < d->nfont; i++) {
        static const char *const F[] = { "swiss", "roman", "modern\\fprq1" },
                                 *const A[] = { "Arial", "Times New Roman", "Courier New" };
        int k = rd_family(d->font[i]);
        putf(o, "{\\f%d\\f%s\\fcharset0 ", i, F[k]);
        words(o, d->font[i], strlen(d->font[i]));
        if (strcmp(d->font[i], A[k])) putf(o, "{\\*\\falt %s}", A[k]);
        put(o, ";}", 2);
    }
    put(o, "}\n{\\colortbl;", -1);
    for (int i = 0; i < x->nc; i++) {
        u32 c = rgb6(x->col[i]);
        putf(o, "\\red%d\\green%d\\blue%d;", c >> 16, c >> 8 & 255, c & 255);
    }
    put(o, "}\n{\\stylesheet", -1);
    for (int i = 0; i < S_FIXED; i++) {
        putf(o, "{\\s%d", i);
        shape(x, &d->st[i].p);
        letters(x, d->st[i].c);
        if (i) put(o, "\\sbasedon0", -1);
        putf(o, "\\snext%d %s;}\n", d->st[i].next < S_FIXED ? d->st[i].next : 0,
            i > S_SUBTITLE && i < S_QUOTE ? sfmt("heading %d", i - S_H1 + 1) : d->st[i].name);
    }
    put(o, "}\n{\\*\\listtable", -1);
    struct rlist *nl = rd_lists(d);
    int numbered = d->lists + (rd_head_list(d) > d->lists);
    for (int k = 1; k <= NUMS + numbered; k++) {
        if (k > 18 && k <= NUMS) continue;
        putf(o, "{\\list\\listtemplateid%d\\listhybrid", k);
        for (int l = 0; l < 9; l++) {
            struct pattr a = { .list = k > NUMS ? LS_NUMBER
                    : k == 2 || k == 3          ? LS_CHECK
                                                : LS_BULLET,
                .checked = k == 3,
                .level = l,
                .mark = k > NUMS ? nl[k - NUMS].mark[l]
                    : k > 3      ? k - 3
                                 : 0 };
            bool head = k > NUMS && nl[k - NUMS].head;
            if (k <= NUMS) {
                putf(o, "{\\listlevel\\levelnfc23\\leveljc0\\levelstartat1\\levelfollow0{\\leveltext\\'01");
                words(o, list_sign(&a), strlen(list_sign(&a)));
                put(o, ";}{\\levelnumbers;}", -1);
            } else {
                static const int N[] = { 0, 0, 4, 3, 2, 1, 0, 22 };
                int kind = list_kind(&a, head), end = list_end(&a, head), f = kind == NK_ALL ? 0 : l, len = 0;
                struct str t = { 0 }, at = { 0 };
                put(&at, "", 0);
                put(&t, end == NE_BOTH ? "(" : "", -1);
                len = end == NE_BOTH;
                for (int q = f; q <= l; q++) {
                    if (q > f) put(&t, ".", 1), len++;
                    putf(&t, "\\'%02x", q);
                    putf(&at, "\\'%02x", ++len);
                }
                if (end != NE_NONE) put(&t, end == NE_DOT ? "." : ")", 1), len++;
                putf(o,
                    "{\\listlevel\\levelnfc%d\\leveljc0\\levelstartat%d\\levelfollow%d{\\leveltext\\'%02x%s;}{\\levelnumbers%s;}",
                    N[kind], nl[k - NUMS].start[l], head ? 1 : 0, len, t.b, at.b);
                free(t.b);
                free(at.b);
            }
            if (head) put(o, "\\fi0\\li0}", -1);
            else putf(o, "\\fi-320\\li%d}", 400 * (l + 1));
        }
        putf(o, "\\listid%d}\n", k);
        flush(x, false);
    }
    put(o, "}{\\*\\listoverridetable", -1);
    for (int k = 1; k <= NUMS + numbered; k++)
        if (k <= 18 || k > NUMS) putf(o, "{\\listoverride\\listid%d\\listoverridecount0\\ls%d}", k, k);
    free(nl);
    put(o, "}\n{\\info{\\title ", -1);
    words(o, d->title, strlen(d->title));
    put(o, "}{\\author ", -1);
    words(o, d->author, strlen(d->author));
    putf(o, "}}\n\\deftab%.0f", (d->tabs > 1 ? d->tabs : 36) * 20);
    putf(o, "\\paperw%.0f\\paperh%.0f\\margl%.0f\\margr%.0f\\margt%.0f\\margb%.0f%s%s\n", d->pw * 20, d->ph * 20,
        d->ml * 20, d->mr * 20, d->mt * 20, d->mb * 20, d->pw > d->ph ? "\\landscape" : "",
        d->skip_first ? "\\titlepg" : "");
    if (d->office && d->larger) put(o, "\\htmautsp", -1);
    if (d->hy > 0) putf(o, "\\headery%.0f", d->hy * 20);
    if (d->fy > 0) putf(o, "\\footery%.0f", d->fy * 20);
    for (int k = 0; k < 4; k++) {
        static const char *const W[] = { "header", "footer", "headerf", "footerf" };
        const char *plain = k == BD_HEAD ? d->head : k == BD_FOOT ? d->foot : "";
        if (k > 1 && !d->skip_first) continue;
        if (!d->band[k].np) {
            if (*plain) band(x, plain, !k);
            continue;
        }
        struct para **p = d->p;
        int np = d->np;
        d->p = d->band[k].p, d->np = d->band[k].np, x->band = true;
        putf(o, "{\\%s", W[k]);
        for (int i = 0; i < d->np;)
            if (d->p[i]->a.tbl) i = table(x, i);
            else para(x, i++, false, false);
        put(o, "}\n", -1);
        d->p = p, d->np = np, x->band = false;
    }
    for (int i = 0; i < d->np;) {
        if (d->p[i]->a.tbl) i = table(x, i);
        else para(x, i++, false, false);
        if (!(i & 63)) cv_part(.8f + .2f * i / d->np);
    }
    put(o, "}\n", 2);
    flush(x, true);
    bool ok = !fclose(x->f) && !x->bad;
    free(x->o.b);
    free(x);
    if (ok && !rename(part, path)) return 0;
    int e = ok ? errno : ENOSPC;
    unlink(part);
    errno = e;
    return -1;
}

// ---- e-books, writing ---------------------------------------------------------------------------
static const struct rpic *PIC[2000];  // the pictures that are in use
static int npic;

static const char *pic_name(const struct rpic *k) {
    static char n[64];
    int i = 0;
    while (i < npic && PIC[i]->data != k->data) i++;
    if (i == npic && npic < LEN(PIC)) PIC[npic++] = k;
    const char *e = !strcmp(k->ext, "jpeg") || !strcmp(k->ext, "jpg") ? "jpg" : !strcmp(k->ext, "gif") ? "gif" : "png";
    snprintf(n, sizeof(n), "images/%d.%s", i + 1, e);
    return n;
}

static void heading_text(struct str *o, const struct para *p) {
    struct str t = { 0 };
    put(&t, "", 0);
    int at = 0;
    for (int r = 0; r < p->nr; at += p->r[r++].n)
        if (!p->r[r].a.pic)
            for (int i = at; i < at + p->r[r].n; i++) put(&t, p->s[i] == '\v' || p->s[i] == '\t' ? " " : p->s + i, 1);
    xsafe(o, t.b, t.n);
    free(t.b);
}

int epub_save(struct rdoc *d, const char *path) {
    struct zipw *z = zip_new();
    struct str s = { 0 }, man = { 0 }, spine = { 0 }, nav = { 0 }, ncx = { 0 };
#define PART(name) (zip_put(z, name, s.b, s.n, true), s.n = 0)
    zip_put(z, "mimetype", "application/epub+zip", 20, false);
    put(&s,
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>",
        -1);
    PART("META-INF/container.xml");
    npic = 0;
    if (d->stale) rd_layout(d);
    // chapters begin at the largest headings of which there are several
    int cut = 0, count[5] = { 0 };
    for (int i = 0; i < d->np; i++)
        if (!d->p[i]->a.tbl && d->p[i]->n) count[MIN(d->st[d->p[i]->a.style].outline, 4)]++;
    for (int l = 1; l < 4 && !cut; l++)
        if (count[l] > 1) cut = l;
    char title[300];
    snprintf(title, sizeof(title), "%s", *d->title ? d->title : base_name(path));
    int chap = 0, point = 0, depth = 0;
    put(&nav, "", 0);
    put(&ncx, "", 0);
    for (int i = 0; i < d->np;) {
        int e = i + 1;
        while (e < d->np &&
            !(!d->p[e]->a.tbl && d->p[e]->n && cut && d->st[d->p[e]->a.style].outline &&
                d->st[d->p[e]->a.style].outline <= cut))
            e++;
        chap++;
        char id[32];
        snprintf(id, sizeof(id), "chap%03d.xhtml", chap);
        put(&s,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>",
            -1);
        xsafe(&s, title, -1);
        put(&s, "</title><link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/></head><body>\n", -1);
        doc_html(d, &s, i, e, pic_name);
        put(&s, "</body></html>\n", -1);
        zip_put(z, sfmt("OEBPS/%s", id), s.b, s.n, true);
        s.n = 0;
        putf(&man, "<item id=\"c%d\" href=\"%s\" media-type=\"application/xhtml+xml\"/>", chap, id);
        putf(&spine, "<itemref idref=\"c%d\"/>", chap);
        bool any = false;
        for (int k = i; k < e; k++) {
            int l = d->st[d->p[k]->a.style].outline;
            if (!l || l > 3 || d->p[k]->a.tbl || !d->p[k]->n) continue;
            int want = MIN(l, depth + 1);
            while (depth >= want) {
                put(&nav, "</li>", 5);
                put(&ncx, "</navPoint>", -1);
                if (--depth >= want) put(&nav, "</ol>", 5);
                else break;
            }
            // depth is now want - 1
            if (want > 1 && depth == want - 1 && nav.n > 4 && strcmp(nav.b + nav.n - 5, "</li>")) put(&nav, "<ol>", 4);
            putf(&nav, "<li><a href=\"%s#h%d\">", id, k);
            heading_text(&nav, d->p[k]);
            put(&nav, "</a>", 4);
            putf(&ncx, "<navPoint id=\"n%d\" playOrder=\"%d\"><navLabel><text>", point + 1, point + 1);
            point++;
            heading_text(&ncx, d->p[k]);
            putf(&ncx, "</text></navLabel><content src=\"%s#h%d\"/>", id, k);
            depth = want;
            any = true;
        }
        if (!any && chap == 1) {  // the pages before the first heading
            putf(&nav, "<li><a href=\"%s\">", id);
            xsafe(&nav, title, -1);
            put(&nav, "</a></li>", -1);
            putf(&ncx, "<navPoint id=\"n0\" playOrder=\"0\"><navLabel><text>");
            xsafe(&ncx, title, -1);
            putf(&ncx, "</text></navLabel><content src=\"%s\"/></navPoint>", id);
        }
        cv_part(.8f + .15f * e / d->np);
        i = e;
    }
    while (depth) {
        put(&nav, "</li>", 5);
        put(&ncx, "</navPoint>", -1);
        if (--depth) put(&nav, "</ol>", 5);
    }
    // a new number for every book
    u8 q[16];
    char uid[60];
    getrandom(q, 16, 0);
    q[6] = (q[6] & 15) | 64;
    q[8] = (q[8] & 63) | 128;
    snprintf(uid, sizeof(uid), "urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", q[0],
        q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11], q[12], q[13], q[14], q[15]);
    put(&s,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents</title><link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/></head><body><nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol>",
        -1);
    put(&s, nav.b, nav.n);
    put(&s, "</ol></nav></body></html>\n", -1);
    PART("OEBPS/nav.xhtml");
    putf(&s,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><head><meta name=\"dtb:uid\" content=\"%s\"/><meta name=\"dtb:depth\" content=\"3\"/><meta name=\"dtb:totalPageCount\" content=\"0\"/><meta name=\"dtb:maxPageNumber\" content=\"0\"/></head><docTitle><text>",
        uid);
    xsafe(&s, title, -1);
    put(&s, "</text></docTitle><navMap>", -1);
    put(&s, ncx.b, ncx.n);
    put(&s, "</navMap></ncx>", -1);
    PART("OEBPS/toc.ncx");
    put(&s,
        "body{margin:1em;line-height:1.45}h1,h2,h3,h4{line-height:1.2;page-break-after:avoid}img{max-width:100%;height:auto}table{border-collapse:collapse;margin:1em 0}td,th{border:1px solid #bbb;padding:4px 8px;vertical-align:top;text-align:left}td p,th p{margin:0}.plain td,.plain th{border:0}pre{background:#f2f4f7;padding:8px;white-space:pre-wrap}blockquote{border-left:3px solid #ccc;margin-left:0;padding-left:1em}.title{font-size:2em;font-weight:bold}.subtitle{font-size:1.2em;color:#667085}.caption{font-size:.85em;font-style:italic}\n",
        -1);
    PART("OEBPS/style.css");
    for (int i = 0; i < npic; i++) {
        const char *n = pic_name(PIC[i]);
        const char *e = file_ext(n);
        size_t m = PIC[i]->n;
        u8 *own = NULL;
        bool as_is = !strcmp(e, "jpg") || !strcmp(e, "gif") || (m > 8 && !memcmp(PIC[i]->data, "\x89PNG", 4));
        if (!as_is && !(own = pic_png(PIC[i]->data, PIC[i]->n, &m))) continue;
        char full[100];
        snprintf(full, sizeof(full), "OEBPS/%s", n);
        zip_put(z, full, own ? own : PIC[i]->data, m, false);
        putf(&man, "<item id=\"p%d\" href=\"%s\" media-type=\"image/%s\"/>", i + 1, n, !strcmp(e, "jpg") ? "jpeg" : e);
        free(own);
    }
    time_t now = time(NULL);
    struct tm t;
    gmtime_r(&now, &t);
    putf(&s,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"uid\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"uid\">%s</dc:identifier><dc:title>",
        uid);
    xsafe(&s, title, -1);
    put(&s, "</dc:title><dc:language>en</dc:language>", -1);
    if (*d->author) {
        put(&s, "<dc:creator>", -1);
        xsafe(&s, d->author, -1);
        put(&s, "</dc:creator>", -1);
    }
    putf(&s,
        "<meta property=\"dcterms:modified\">%04d-%02d-%02dT%02d:%02d:%02dZ</meta></metadata><manifest><item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/><item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/><item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>",
        t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    put(&s, man.b, man.n);
    put(&s, "</manifest><spine toc=\"ncx\">", -1);
    put(&s, spine.b, spine.n);
    put(&s, "</spine></package>", -1);
    PART("OEBPS/content.opf");
#undef PART
    free(s.b);
    free(man.b);
    free(spine.b);
    free(nav.b);
    free(ncx.b);
    return zip_write(z, path);
}

// ---- e-books, reading ---------------------------------------------------------------------------
int epub_load(struct rdoc *d, struct zipf *z, char *err, int en) {
    struct xml *c = zip_xml(z, "META-INF/container.xml");
    const char *full = c ? xa(xk(c->root, "container/rootfiles/rootfile"), "full-path") : NULL;
    char opf[512] = "", dir[512];
    if (full) snprintf(opf, sizeof(opf), "%s", full);
    xml_free(c);
    struct xml *p = *opf ? zip_xml(z, opf) : NULL;
    struct xn *k = p ? xk(p->root, "package") : NULL;
    if (!k) {
        snprintf(err, en, "This is no e-book, or it is damaged.");
        xml_free(p);
        return -1;
    }
    if (zip_name(z, 0)) {
        size_t n;
        char *e = zip_get(z, "META-INF/encryption.xml", &n);
        bool locked = e && strstr(e, "EncryptedData") && strstr(e, ".xhtml") != NULL;
        free(e);
        if (locked) {
            snprintf(err, en,
                "This e-book is protected against copying (DRM). It only opens in the app of the shop it comes from.");
            xml_free(p);
            return -1;
        }
    }
    snprintf(dir, sizeof(dir), "%s", opf);
    char *sl = strrchr(dir, '/');
    if (sl) *sl = 0;
    else *dir = 0;
    struct str t = { 0 };
    xtext(xk(k, "metadata/title"), &t);
    if (t.n) snprintf(d->title, sizeof(d->title), "%s", t.b);
    t.n = 0;
    xtext(xk(k, "metadata/creator"), &t);
    if (t.n) snprintf(d->author, sizeof(d->author), "%s", t.b);
    free(t.b);
    int good = 0;
    for (struct xn *r = xk(k, "spine/itemref"); r; r = xnext(r)) {
        const char *id = xa(r, "idref"), *href = NULL, *lin = xa(r, "linear");
        if (lin && !strcmp(lin, "no")) continue;
        for (struct xn *i = xk(k, "manifest/item"); i && id && !href; i = xnext(i))
            if (xa(i, "id") && !strcmp(xa(i, "id"), id)) {
                const char *pr = xa(i, "properties");
                if (!(pr && strstr(pr, "nav"))) href = xa(i, "href");
                break;
            }
        if (!href) continue;
        char part[600], q[600], *w = q;
        for (const char *s = href; *s && *s != '#' && w < q + sizeof(q) - 1;) {  // "chapter%201.xhtml"
            unsigned v;
            if (*s == '%' && sscanf(s + 1, "%2x", &v) == 1 && isxdigit((u8)s[1]) && isxdigit((u8)s[2]))
                *w++ = v, s += 3;
            else *w++ = *s++;
        }
        *w = 0;
        snprintf(part, sizeof(part), "%s", rel_path(dir, q));
        size_t n;
        char *s = zip_get(z, part, &n);
        if (!s) continue;
        int was = d->np;
        char title[200];
        snprintf(title, sizeof(title), "%s", d->title);
        char *e = strrchr(part, '/');
        if (e) *e = 0;
        else *part = 0;
        doc_html_in(d, s, n, z, part);
        snprintf(d->title, sizeof(d->title), "%s", title);
        free(s);
        while (d->np > was && !d->p[d->np - 1]->n && !d->p[d->np - 1]->a.tbl) rp_free(d->p[--d->np]);
        if (d->np > was && good++) {  // a chapter starts a page
            int i = was;
            while (i < d->np && d->p[i]->a.tbl) i++;
            if (i < d->np) d->p[i]->a.page_break = 1;
        }
    }
    xml_free(p);
    if (!good) {
        snprintf(err, en, "There is no text in this e-book.");
        return -1;
    }
    return 0;
}
