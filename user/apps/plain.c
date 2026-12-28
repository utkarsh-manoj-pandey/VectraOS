// SPDX-License-Identifier: GPL-3.0-or-later
// Text documents as Markdown, with their pictures in a folder next to the file, and as plain text.
#include "convert.h"

#include <sys/stat.h>

u8 *pic_png(const u8 *b, size_t n, size_t *m) {  // for formats that only know PNG and JPEG
    struct image *im = image_decode_most(b, n, 6e6f, NULL, NULL);
    return im ? png_of(im, m) : NULL;
}

// ---- Markdown -----------------------------------------------------------------------------------
#define FRAME "\xF0\x9F\x96\xBC"  // the sign in front of a picture of the internet, see T_img in docfmt.c

struct mdw {
    struct rdoc *d;
    struct str o;
    char dir[PATH_MAX], folder[300];  // where the file is, and the folder for its pictures in there
    struct {
        const u8 *data;
        char name[32];
    } *pic;
    int npic;
    bool made, bad;
};

static void link_put(struct str *o, const char *s) {  // the target in (…)
    for (; *s; s++)
        if (strchr(" ()<>\"\\", *s) || (u8)*s < 32) putf(o, "%%%02X", (u8)*s);
        else put(o, s, 1);
}

static void pic_name(struct mdw *w, const struct rpic *k, struct str *o) {  // writes the file of a picture and its name
    struct stat st;
    if (k->src && *k->src) {  // it was a file next to the document, and still is
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s", w->dir, k->src);
        if (!stat(p, &st) && (size_t)st.st_size == k->n) {
            link_put(o, k->src);
            return;
        }
    }
    int i = 0;
    while (i < w->npic && w->pic[i].data != k->data) i++;
    if (i == w->npic) {
        size_t n = k->n;
        u8 *own = NULL;
        const u8 *b = k->data;
        bool jpg = n > 3 && b[0] == 0xFF && b[1] == 0xD8, png = n > 8 && !memcmp(b, "\x89PNG", 4),
             gif = n > 6 && !memcmp(b, "GIF8", 4);
        if (!jpg && !png && !gif && (own = pic_png(b, n, &n))) b = own, png = true;
        w->pic = realloc(w->pic, (w->npic + 1) * sizeof(*w->pic));
        w->pic[w->npic].data = k->data;
        *w->pic[w->npic].name = 0;
        char p[PATH_MAX], f[32];
        snprintf(f, sizeof(f), "%d.%s", w->npic + 1, jpg ? "jpg" : gif ? "gif" : "png");
        snprintf(p, sizeof(p), "%s/%s", w->dir, w->folder);
        if (jpg || png || gif) {
            if (!w->made) w->made = !mkdir(p, 0755) || errno == EEXIST;
            snprintf(p, sizeof(p), "%s/%s/%s", w->dir, w->folder, f);
            if (!w->made || write_file(p, b, n)) w->bad = true;
            else strcpy(w->pic[w->npic].name, f);
        }
        w->npic++;
        free(own);
    }
    if (*w->pic[i].name) {
        link_put(o, w->folder);
        putf(o, "/%s", w->pic[i].name);
    }
}

static bool special(const char *s, int i, int n) {  // would mean something else to a reader of Markdown
    if (strchr("*_`[]\\", s[i])) return true;
    if (s[i] == '<') return i + 1 < n && (isalpha((u8)s[i + 1]) || strchr("/!?", s[i + 1]));
    if (s[i] == '~') return i + 1 < n && s[i + 1] == '~';
    if (s[i] == '&') {
        int k = i + 1;
        while (k < n && (isalnum((u8)s[k]) || s[k] == '#')) k++;
        return k > i + 1 && k < n && s[k] == ';';
    }
    return false;
}

static void md_text(
    struct mdw *w, const struct para *p, const char *brk) {  // brk: what a new line in the paragraph becomes
    struct rdoc *d = w->d;
    struct str *o = &w->o;
    int at = 0;
    struct cattr base = d->st[p->a.style].c;
    if (p->a.tbl && !p->a.row) base.fl |= C_BOLD;  // the first row of a table is bold anyway
    const char *s0 = p->s;
    int lead = 0;  // letters at the start that would make a list, a heading or a quote of the paragraph
    if (p->n && p->nr && !p->r[0].a.pic) {
        if (strchr("-+", s0[0]) && (p->n == 1 || s0[1] == ' ' || s0[1] == '-')) lead = 1;
        if (strchr("#>", s0[0])) lead = 1;
        int k = 0;
        while (k < p->n && isdigit((u8)s0[k])) k++;
        if (k && k < 10 && k < p->n && (s0[k] == '.' || s0[k] == ')') && (k + 1 == p->n || s0[k + 1] == ' '))
            lead = k + 1;
    }
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        int n = p->r[r].n;
        const char *s = p->s + at;
        int from = at;
        at += n;
        if (!n) continue;
        if (a.pic && a.pic <= d->npic) {
            for (int i = 0; i + 3 <= n; i += 3) {
                const struct rpic *k = &d->pic[a.pic - 1];
                struct str f = { 0 };
                put(&f, "", 0);
                pic_name(w, k, &f);
                if (f.n) {
                    put(o, "![", 2);
                    for (const char *t = k->alt; t && *t; t++)
                        if (!strchr("[]\n", *t)) put(o, t, 1);
                    putf(o, "](%s)", f.b);
                }
                free(f.b);
            }
            continue;
        }
        const char *link = a.link && a.link <= d->nlink ? d->link[a.link - 1] : NULL;
        if (link && n > 4 && !memcmp(s, FRAME, 4)) {  // a picture of the internet
            int k = 4;
            while (k < n && (s[k] == ' ' || (u8)s[k] >= 0xEF)) k++;
            const struct crun *e = r + 1 < p->nr ? &p->r[r + 1] : NULL;
            bool in = e && e->n == 4 && !memcmp(p->s + at, " \xE2\x86\x97", 4) && e->a.link && e->a.link <= d->nlink;
            put(o, in ? "[![" : "![", -1);
            put(o, s + k, n - k);
            put(o, "](", 2);
            link_put(o, link);
            put(o, ")", 1);
            if (in) {
                put(o, "](", 2);
                link_put(o, d->link[e->a.link - 1]);
                put(o, ")", 1);
                r++;
                at += e->n;
            }
            continue;
        }
        int f = a.fl & ~(base.fl & (C_BOLD | C_ITALIC)), x = 0, y = n;
        while (x < n && strchr(" \v\t", s[x])) x++;
        while (y > x && strchr(" \v\t", s[y - 1])) y--;
        for (int i = 0; i < x; i++) put(o, s[i] == '\v' ? brk : s + i, s[i] == '\v' ? -1 : 1);
        if (x == n) continue;
        bool code = rd_family(d->font[a.font]) == 2 && a.font != base.font && !memchr(s + x, '\v', y - x);
        const char *m = code ? "" : (f & 3) == 3 ? "***" : f & C_BOLD ? "**" : f & C_ITALIC ? "*" : "";
        bool strike = f & C_STRIKE && !code, under = f & C_UNDER && !code && !link;
        const char *tick = memchr(s + x, '`', y - x) ? "``" : "`";
        if (link) put(o, "[", 1);
        if (strike) put(o, "~~", 2);
        put(o, m, -1);
        if (under) put(o, "<u>", 3);
        if (f & C_SUPER) put(o, "<sup>", 5);
        else if (f & C_SUB) put(o, "<sub>", 5);
        if (code) put(o, tick, -1);
        if (code && s[x] == '`') put(o, " ", 1);
        for (int i = x; i < y; i++) {
            if (s[i] == '\v') {
                put(o, brk, -1);
                continue;
            }
            if (s[i] == '|' && p->a.tbl) put(o, "\\", 1);
            else if (!code && (special(s, i, y) || (lead && from + i == lead - 1))) put(o, "\\", 1);
            put(o, s + i, 1);
        }
        if (code && s[y - 1] == '`') put(o, " ", 1);
        if (code) put(o, tick, -1);
        if (f & C_SUPER) put(o, "</sup>", 6);
        else if (f & C_SUB) put(o, "</sub>", 6);
        if (under) put(o, "</u>", 4);
        put(o, m, -1);
        if (strike) put(o, "~~", 2);
        if (link) {
            put(o, "](", 2);
            link_put(o, link);
            put(o, ")", 1);
        }
        for (int i = y; i < n; i++) put(o, s[i] == '\v' ? brk : s + i, s[i] == '\v' ? -1 : 1);
    }
}

int text_cols(const char *s, int n) {  // columns that a text takes on a terminal
    int k = 0;
    u32 c;
    for (int i = 0, l; i < n && s[i] && (l = utf8_get(s + i, &c)) > 0; i += l)
        k += (c >= 0x2E80 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFF60) ||
                (c >= 0x1F300 && c <= 0x1FAFF)
            ? 2
            : (c >= 0x300 && c < 0x370) || c == 0x200D || c == 0xFE0F ? 0
                                                                      : 1;
    return k;
}

static void pad(struct str *o, int n) {
    for (; n > 0; n--) put(o, " ", 1);
}

// the cells of a table as texts: what comes back is rows * cols strings
struct grid2 {
    int rows, cols;
    char **s;
    u8 *al;  // per column: A_LEFT, A_CENTER or A_RIGHT, when all cells below the first row agree
};

static struct grid2 grid_of(
    struct rdoc *d, int *at, void (*text)(void *arg, const struct para *p, struct str *o), void *arg) {
    int i = *at, e = i;
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id);
    struct grid2 g = { .cols = t ? t->ncol : 1 };
    while (e < d->np && d->p[e]->a.tbl == id) {
        g.rows = MAX(g.rows, d->p[e]->a.row + 1);
        g.cols = MAX(g.cols, d->p[e]->a.col + 1);
        e++;
    }
    g.s = calloc((size_t)g.rows * g.cols, sizeof(char *));
    g.al = calloc(g.cols, 1);
    int *seen = calloc(g.cols, sizeof(int));
    while (i < e) {
        int row = d->p[i]->a.row, col = d->p[i]->a.col, k = i, al = d->p[i]->a.align;
        struct str o = { 0 };
        put(&o, "", 0);
        bool any = false;
        for (; k < e && d->p[k]->a.row == row && d->p[k]->a.col == col; k++) {
            any |= d->p[k]->n > 0;
            if (k > i) put(&o, "\n", 1);
            text(arg, d->p[k], &o);
        }
        if (row && any) {
            if (al == A_JUSTIFY) al = A_LEFT;
            if (!seen[col]++) g.al[col] = al;
            else if (g.al[col] != al) g.al[col] = A_LEFT;
        }
        g.s[(size_t)row * g.cols + col] = o.b;
        i = k;
    }
    free(seen);
    *at = e;
    return g;
}

static void grid_free(struct grid2 *g) {
    for (size_t i = 0; i < (size_t)g->rows * g->cols; i++) free(g->s[i]);
    free(g->s);
    free(g->al);
}

static void md_cell(void *arg, const struct para *p, struct str *o) {
    struct mdw *w = arg;
    struct str was = w->o;
    w->o = (struct str){ 0 };
    put(&w->o, "", 0);
    if (p->a.list) {
        for (int i = 0; i < p->a.level; i++) put(&w->o, "&nbsp;&nbsp;", -1);
        if (p->a.list == LS_NUMBER) putf(&w->o, "%s ", p->mark);
        else put(&w->o, p->a.list == LS_CHECK ? p->a.checked ? "☑ " : "☐ " : "• ", -1);
    }
    md_text(w, p, "<br>");
    put(o, w->o.b, w->o.n);
    free(w->o.b);
    w->o = was;
}

static int md_table(struct mdw *w, int i) {
    struct grid2 g = grid_of(w->d, &i, md_cell, w);
    struct str *o = &w->o;
    int *cw = calloc(g.cols, sizeof(int));
    for (int r = 0; r < g.rows && r < 2000; r++)
        for (int c = 0; c < g.cols; c++) {
            char **s = &g.s[(size_t)r * g.cols + c];
            if (!*s) continue;
            if (strchr(*s, '\n')) {  // several paragraphs in one cell
                struct str t = { 0 };
                put(&t, "", 0);
                for (const char *q = *s; *q; q++) put(&t, *q == '\n' ? "<br>" : q, *q == '\n' ? 4 : 1);
                free(*s);
                *s = t.b;
            }
            int l = text_cols(*s, INT_MAX);
            if (l <= 40) cw[c] = MAX(cw[c], l);
        }
    for (int r = 0; r < g.rows; r++) {
        put(o, "|", 1);
        for (int c = 0; c < g.cols; c++) {
            const char *s = g.s[(size_t)r * g.cols + c];
            if (!s) s = "";
            int l = MAX(MAX(cw[c], 3) - text_cols(s, INT_MAX), 0),
                a = g.al[c] == A_RIGHT ? l
                : g.al[c] == A_CENTER  ? l / 2
                                       : 0;
            put(o, " ", 1);
            pad(o, a);
            put(o, s, -1);
            pad(o, l - a);
            put(o, " |", 2);
        }
        put(o, "\n", 1);
        if (r) continue;
        put(o, "|", 1);
        for (int c = 0; c < g.cols; c++) {
            put(o, g.al[c] == A_CENTER ? " :" : " ", -1);
            for (int k = MAX(cw[c], 3) - (g.al[c] == A_CENTER ? 2 : g.al[c] == A_RIGHT); k > 0; k--) put(o, "-", 1);
            put(o, g.al[c] ? ": |" : " |", -1);
        }
        put(o, "\n", 1);
    }
    put(o, "\n", 1);
    free(cw);
    grid_free(&g);
    return i;
}

int md_save(struct rdoc *d, const char *path) {
    struct mdw *w = calloc(1, sizeof(*w));
    struct str *o = &w->o;
    w->d = d;
    snprintf(w->dir, sizeof(w->dir), "%s", path);
    char *sl = strrchr(w->dir, '/');
    if (sl) *sl = 0;
    else strcpy(w->dir, ".");
    snprintf(w->folder, sizeof(w->folder), "%.200s", base_name(path));
    char *dot = strrchr(w->folder, '.');
    if (dot && dot != w->folder) *dot = 0;
    strcat(w->folder, "-pictures");
    put(o, "", 0);
    if (d->stale) rd_layout(d);
    int stack[10], ns = 0;
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL, *e = i + 1 < d->np ? d->p[i + 1] : NULL;
        int h = d->st[p->a.style].outline;
        bool head = h && !p->a.tbl;
        int in = ns ? MIN(rd_in_item(d, i), ns) : 0;
        if ((!p->a.list && !in) || head) ns = 0;
        if (p->a.tbl) {
            i = md_table(w, i);
            continue;
        }
        i++;
        if (p->a.rule) {
            put(o, "---\n\n", -1);
            continue;
        }
        if (p->a.style == S_CODE) {
            if (!b || b->a.style != S_CODE || b->a.tbl) put(o, "```\n", 4);
            for (int k = 0; k < p->n; k++) put(o, p->s[k] == '\v' ? "\n" : p->s + k, 1);
            put(o, "\n", 1);
            if (!e || e->a.style != S_CODE || e->a.tbl) put(o, "```\n\n", 5);
            continue;
        }
        if (in) {  // goes on below an entry
            if (o->n > 1 && o->b[o->n - 2] != '\n') put(o, "\n", 1);
            for (int k = 0; k < in; k++) put(o, "    ", 4);
            char br[64] = "  \n";
            for (int k = 0; k < in; k++) strcat(br, "    ");
            md_text(w, p, br);
            put(o, "\n\n", 2);
            continue;
        }
        if (p->a.list && !head) {
            while (ns && stack[ns - 1] >= p->a.level) ns--;
            for (int k = 0; k < ns; k++) put(o, "    ", 4);
            char in[64] = "  \n    ";
            for (int k = 0; k < ns; k++) strcat(in, "    ");
            if (ns < LEN(stack)) stack[ns++] = p->a.level;
            if (p->a.list == LS_NUMBER)
                putf(o, "%d%c ", MAX(p->num, 1),
                    list_end(&p->a, false) == NE_PAREN || list_end(&p->a, false) == NE_BOTH ? ')' : '.');
            else put(o, p->a.list == LS_CHECK ? p->a.checked ? "- [x] " : "- [ ] " : "- ", -1);
            md_text(w, p, in);
            int k = i - 1;
            if (e && e->a.list && !e->a.tbl)
                while (k >= 0 && d->p[k]->a.list && !d->p[k]->a.tbl && d->p[k]->a.level > e->a.level) k--;
            bool more = e && e->a.list && !e->a.tbl &&
                (e->a.level > p->a.level || k < 0 || d->p[k]->a.level != e->a.level ||
                    (d->p[k]->a.list == LS_NUMBER) == (e->a.list == LS_NUMBER));
            put(o, more ? "\n" : "\n\n", -1);
            // two numbered lists in a row would be one
            if (e && !e->a.level && !e->a.tbl && e->lid && !d->st[e->a.style].outline) {
                int q = i - 1;
                while (q > 0 && d->p[q]->a.list && d->p[q]->a.level) q--;
                if (d->p[q]->lid && d->p[q]->lid != e->lid) put(o, "\n<!-- -->\n\n", -1);
            }
            continue;
        }
        if (!p->n) continue;
        if (h || p->a.style == S_TITLE) {
            for (int k = 0; k < (h ? h : 1); k++) put(o, "#", 1);
            put(o, " ", 1);
            if (p->a.list) putf(o, "%s ", p->mark);
        }
        bool quote = p->a.style == S_QUOTE;
        if (quote) put(o, "> ", 2);
        md_text(w, p, h || p->a.style == S_TITLE ? " " : quote ? "  \n> " : "  \n");
        put(o, quote && e && e->a.style == S_QUOTE && !e->a.tbl ? "\n>\n" : "\n\n", -1);
    }
    while (o->n > 1 && o->b[o->n - 1] == '\n' && o->b[o->n - 2] == '\n') o->b[--o->n] = 0;
    int r = write_file(path, o->b, o->n);
    if (w->made && w->npic) cv_note("The pictures are in the folder “%s” next to the file", w->folder);
    if (w->bad) cv_note("Some pictures could not be written");
    free(o->b);
    free(w->pic);
    free(w);
    return r;
}

// ---- plain text ---------------------------------------------------------------------------------
static void raise_digits(struct str *o, const char *s, int n, bool up) {  // x2 -> x², H2O -> H₂O
    static const char *const UP[] = { "⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹" };
    bool all = n > 0;
    for (int i = 0; i < n; i++) all &= isdigit((u8)s[i]) || s[i] == '+' || s[i] == '-';
    for (int i = 0; i < n; i++)
        if (!all) put(o, s + i, 1);
        else if (s[i] == '+') put(o, up ? "⁺" : "₊", -1);
        else if (s[i] == '-') put(o, up ? "⁻" : "₋", -1);
        else if (up) put(o, UP[s[i] - '0'], -1);
        else putf(o, "\xE2\x82%c", 0x80 + s[i] - '0');
}

static void txt_text(void *arg, const struct para *p, struct str *o) {
    int at = 0;
    if (p->a.list && p->a.tbl) {
        pad(o, 2 * p->a.level);
        if (p->a.list == LS_NUMBER) putf(o, "%s ", p->mark);
        else put(o, p->a.list == LS_CHECK ? p->a.checked ? "[x] " : "[ ] " : "- ", -1);
    }
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        const char *s = p->s + at;
        int n = p->r[r].n;
        at += n;
        if (a.pic) continue;
        if (a.fl & (C_SUPER | C_SUB)) raise_digits(o, s, n, a.fl & C_SUPER);
        else
            for (int i = 0; i < n; i++)
                if (s[i] != '\v') put(o, s + i, 1);
                else {
                    put(o, "\n", 1);
                    if (!p->a.tbl) pad(o, *(int *)arg);
                }
    }
}

static int txt_table(struct rdoc *d, struct str *o, int i) {
    int in = 0, first = i;
    struct grid2 g = grid_of(d, &i, txt_text, &in);
    int *w = calloc(g.cols, sizeof(int)), most = 1;
    for (int r = 0; r < g.rows; r++)
        for (int c = 0; c < g.cols; c++) {
            char *s = g.s[(size_t)r * g.cols + c];
            for (char *q = s; q && *q; q++)
                if (*q == '\t') *q = ' ';
            for (const char *q = s; q && *q; q += *q == '\n') {
                int l = strcspn(q, "\n");
                w[c] = MAX(w[c], text_cols(q, l));
                q += l;
            }
            most = MAX(most, w[c]);
        }
    int room = MAX(110 - 2 * (g.cols - 1), 10 * g.cols), cap = most;
    for (; cap > 10; cap--) {
        int sum = 0;
        for (int c = 0; c < g.cols; c++) sum += MIN(w[c], cap);
        if (sum <= room) break;
    }
    bool tall = false;
    for (int c = 0; c < g.cols; c++) w[c] = MIN(w[c], cap);
    const char **at = calloc(g.cols, sizeof(char *));
    for (int pass = 0; pass < 2; pass++)
        for (int r = 0; r < g.rows; r++) {
            int lines = 0;
            for (int c = 0; c < g.cols; c++) at[c] = g.s[(size_t)r * g.cols + c];
            for (bool more = true; more; lines++) {
                more = false;
                int gap = 0;
                for (int c = 0; c < g.cols; c++) {
                    const char *s = at[c] ? at[c] : "";
                    int l = strcspn(s, "\n"), k = 0, cut = 0, wide = 0;
                    if (text_cols(s, l) > w[c]) {  // as many words as there is room for
                        for (int q; k < l; k += q) {
                            u32 u;
                            q = MAX(utf8_get(s + k, &u), 1);
                            wide += text_cols(s + k, q);
                            if (wide > w[c]) break;
                            if (s[k] == ' ') cut = k;
                        }
                        l = cut ? cut : MAX(k, 1);
                    }
                    int l1 = l;
                    while (l1 && s[l1 - 1] == ' ') l1--;
                    int free_ = MAX(w[c] - text_cols(s, l1), 0),
                        left = g.al[c] == A_RIGHT ? free_
                        : g.al[c] == A_CENTER     ? free_ / 2
                                                  : 0;
                    if (pass && l1) {
                        pad(o, gap + left);
                        put(o, s, l1);
                        gap = free_ - left + 2;
                    } else gap += w[c] + 2;
                    s += l;
                    while (*s == ' ') s++;
                    if (*s == '\n') s++;
                    at[c] = s;
                    more |= *s != 0;
                }
                if (pass) put(o, "\n", 1);
            }
            tall |= lines > 1;
            if (pass && !r && d->p[first]->a.head && g.rows > 1) {
                for (int c = 0; c < g.cols; c++) {
                    if (c) pad(o, 2);
                    for (int k = 0; k < MAX(w[c], 1); k++) put(o, "-", 1);
                }
                put(o, "\n", 1);
            } else if (pass && tall && r + 1 < g.rows) put(o, "\n", 1);
        }
    free(at);
    free(w);
    grid_free(&g);
    return i;
}

int txt_save(struct rdoc *d, const char *path) {
    struct str o = { 0 };
    put(&o, "", 0);
    if (d->stale) rd_layout(d);
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL;
        // room between paragraphs becomes an empty line, but not in lists and code
        bool apart = b &&
            ((b->a.tbl != 0) != (p->a.tbl != 0) || b->a.tbl != p->a.tbl ||
                (!(b->a.list && p->a.list) && !(b->a.style == S_CODE && p->a.style == S_CODE) &&
                    b->a.after + p->a.before >= 4) ||
                (!b->a.list != !p->a.list && b->a.after + p->a.before > 0));
        if (b && !p->a.tbl && !b->a.tbl && (p->a.rule || b->a.rule)) apart = true;
        if (b && b->a.list && p->a.list && !p->a.level) {  // another list
            int q = i - 1;
            while (q > 0 && d->p[q]->a.list && d->p[q]->a.level) q--;
            if (d->p[q]->a.list != p->a.list || (d->p[q]->lid != p->lid && p->num <= 1)) apart = true;
        }
        if (b && rd_in_item(d, i)) apart = false;
        if (apart && o.n > 1 && !(o.b[o.n - 1] == '\n' && o.b[o.n - 2] == '\n')) put(&o, "\n", 1);
        if (p->a.tbl) {
            i = txt_table(d, &o, i);
            continue;
        }
        bool head = p->mw > 0;
        int in = p->a.list && !head ? 4 * p->a.level : p->a.style == S_QUOTE ? 4 : 4 * rd_in_item(d, i);
        i++;
        if (p->a.rule) {
            put(&o, "----------------------------------------\n", -1);
            continue;
        }
        pad(&o, in);
        if (p->a.list) {
            int was = o.n;
            if (p->a.list == LS_NUMBER) putf(&o, "%s ", p->mark);
            else put(&o, p->a.list == LS_CHECK ? p->a.checked ? "[x] " : "[ ] " : "- ", -1);
            in += o.n - was;
        }
        int was = o.n;
        txt_text(&in, p, &o);
        bool pic = false;
        for (int r = 0; r < p->nr; r++) pic |= p->r[r].a.pic != 0;
        if (pic && o.n == was) continue;  // only a picture
        put(&o, "\n", 1);
    }
    int r = write_file(path, o.b, o.n);
    free(o.b);
    return r;
}
