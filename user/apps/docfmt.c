// SPDX-License-Identifier: GPL-3.0-or-later
// Reads and writes text documents: docx (Office Open XML), html, Markdown, plain text; reads odt and rtf; writes PDF.
// The others are in odf.c (odt), textout.c (rtf, e-books) and olddoc.c.
#include "convert.h"
#include "odf.h"
#include "pdf.h"

#define OWN_APP "Vectra Writer"  // what our files say about who made them

static color hex_color(const char *v, color other) {
    if (!v || strlen(v) < 6 || !strcmp(v, "auto")) return other;
    if (*v == '#') v++;
    char *e;
    u32 c = strtoul(v, &e, 16);
    return e - v == 6 ? c ? RGB(c) : RGB(0x000001) : other;
}

static double len_pt(const char *v, double other) {
    if (!v) return other;
    char *e;
    double n = strtod(v, &e);
    if (e == v) return other;
    return !strncmp(e, "cm", 2) ? n * 28.3465
        : !strncmp(e, "mm", 2)  ? n * 2.83465
        : !strncmp(e, "in", 2)  ? n * 72
        : !strncmp(e, "px", 2)  ? n * 0.75
                                : n;
}

static bool on(const struct xn *n) {
    const char *v = xa(n, "val");
    return n && !(v && (!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "off") || !strcmp(v, "none")));
}

static const struct {
    const char *n;
    u32 c;
} MARKERS[] = { { "yellow", 0xFFFF00 }, { "green", 0x00FF00 }, { "cyan", 0x00FFFF }, { "magenta", 0xFF00FF },
    { "blue", 0x0000FF }, { "red", 0xFF0000 }, { "darkBlue", 0x000080 }, { "darkCyan", 0x008080 },
    { "darkGreen", 0x008000 }, { "darkMagenta", 0x800080 }, { "darkRed", 0x800000 }, { "darkYellow", 0x808000 },
    { "darkGray", 0x808080 }, { "lightGray", 0xC0C0C0 }, { "black", 0x000001 }, { "white", 0xFFFFFF } };
static const char *const FIXED[S_FIXED] = { "normal", "title", "subtitle", "heading 1", "heading 2", "heading 3",
    "heading 4", "quote", "code", "caption" };

// ---- footnotes and text boxes: met in the middle of a paragraph, they stand below it or at the end ----------------
struct aside {
    struct para **p;
    int n, count;
};

static void aside_take(struct rdoc *d, struct aside *o, int from) {  // the paragraphs that came since `from`
    int n = d->np - from;
    if (n <= 0) return;
    o->p = realloc(o->p, (o->n + n) * sizeof(*o->p));
    memcpy(o->p + o->n, d->p + from, n * sizeof(*o->p));
    o->n += n;
    d->np = from;
}

static void aside_put(struct rdoc *d, struct aside *o, int from) {
    for (int i = from; i < o->n; i++) rd_push(d, o->p[i]);
    o->n = MIN(o->n, from);
}

static void notes_put(struct rdoc *d, struct aside *o) {  // the notes, below a line at the end of the text
    if (o->n) {
        struct para *p = rp_new(d, 0);
        p->a.rule = 1;
        rd_push(d, p);
        d->lost |= LOST_NOTES;
    }
    for (int i = 0; i < o->n; i++) o->p[i]->a.page_break = 0;
    aside_put(d, o, 0);
    free(o->p);
}

static void note_mark(struct para *p, const char *no) {  // its number in front
    struct para *q = rp_copy(p);
    struct cattr a = q->r[0].a;
    a.fl |= C_SUPER;
    a.link = a.pic = 0;
    rp_cut(p, 0, p->n);
    rp_add(p, no, strlen(no), a);
    a.fl &= ~C_SUPER;
    if (q->n && *q->s != ' ') rp_add(p, " ", 1, a);
    for (int r = 0, at = 0; r < q->nr; at += q->r[r++].n) rp_add(p, q->s + at, q->r[r].n, q->r[r].a);
    rp_free(q);
}

// tables whose rows only say where their cells end: the columns of the whole table; paragraphs have the number of the
// cell
void tbl_grid(struct rdoc *d, u32 id, const struct tcell *c, int n) {
    struct rtable *t = rd_table(d, id);
    if (!t || !n) return;
    float *b = malloc(2 * n * sizeof(*b)), near_ = 1.5f;
    int nb, rows = 0;
    for (int i = 0; i < n; i++) rows = MAX(rows, c[i].row + 1);
    for (;; near_ *= 1.5f) {
        nb = 0;
        for (int i = 0; i < n; i++)
            for (int e = 0; e < 2; e++) {
                float v = e ? c[i].x1 : c[i].x0;
                int at = nb;
                while (at > 0 && b[at - 1] > v) at--;
                if ((at > 0 && v - b[at - 1] < near_) || (at < nb && b[at] - v < near_)) continue;
                memmove(b + at + 1, b + at, (nb - at) * sizeof(*b));
                b[at] = v;
                nb++;
            }
        if (nb <= 33) break;
    }
    int *first = malloc(rows * sizeof(int));
    memset(first, -1, rows * sizeof(int));
    for (int i = n - 1; i >= 0; i--) first[c[i].row] = i;
#define EDGE(v)                                                   \
    ({                                                            \
        int _k = 0;                                               \
        for (int _i = 1; _i < nb; _i++)                           \
            if (fabsf(b[_i] - (v)) < fabsf(b[_k] - (v))) _k = _i; \
        _k;                                                       \
    })
    for (int i = d->np - 1; i >= 0; i--) {
        struct pattr *a = &d->p[i]->a;
        if (a->tbl != id) continue;
        if (a->row >= rows || first[a->row] < 0) continue;
        int k = first[a->row] + a->col, e = k;
        if (k >= n || c[k].row != a->row) k = e = first[a->row] + MAX(0, a->col - 1);
        if (k >= n || c[k].row != a->row) continue;
        while (c[k].join && k > first[a->row]) k--;
        while (e + 1 < n && c[e + 1].row == a->row && c[e + 1].join) e++;
        int x = EDGE(c[k].x0), y = EDGE(c[e].x1);
        a->col = MIN(x, 31);
        a->span = MAX(1, MIN(y, 32) - a->col);
    }
#undef EDGE
    t->ncol = CLAMP(nb - 1, 1, 32);
    for (int i = 0; i < t->ncol; i++) t->w[i] = nb > 1 ? clampf(b[i + 1] - b[i], 3, 1500) : 100;
    free(b);
    free(first);
}

static void tbl_empty(struct rdoc *d, u32 id) {  // a joined cell left empty paragraphs behind: only one of them stays
    int k = 0;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i], *q = k ? d->p[k - 1] : NULL;
        if (p->a.tbl == id && q && q->a.tbl == id && q->a.row == p->a.row && q->a.col == p->a.col && !p->n &&
            !p->a.list) {
            rp_free(p);
            continue;
        }
        d->p[k++] = p;
    }
    d->np = k;
}

// ---- docx, reading ------------------------------------------------------------------------------
struct look {
    struct cattr c;
    struct pattr p;
    int outline;
    int num;  // of its list in dx.num, from 1
};

struct tover {  // what the style of a table says about the text in a cell
    struct cattr c;
    struct look l;
    bool size, font, space, align;
    color shade, lines;
};

struct dnum {  // a list as numbering.xml describes it
    const char *id;
    u16 lst;
    int base;  // the level of its first level: single lists only differ in how far they are indented
    struct {
        u8 kind, mark, checked;  // LS_*
        u16 start, again;        // again: the first entry with this id has this number
        u8 head;                 // the mark in a heading
        bool placed;             // it says where its entries stand
        float left, first;
    } l[9];
};

enum { RM_CAPS = 1, RM_HIDE = 2 };  // what a run says that struct cattr has no place for

struct dx {
    struct rdoc *d;
    struct zipf *z;
    struct xml *doc, *styles, *nums, *rels, *theme;
    struct {
        const char *id;
        int to;
        u8 more;
    } map[400];
    int nmap;
    struct dnum *num;  // lists that were used so far
    int nnum;
    struct {
        const char *abs;  // its abstractNum: all lists with the same one count on together
        bool used[9];
    } *lst;
    int nlst;
    struct cattr base;
    struct pattr pbase;
    char err[128];
    struct para *cur;
    struct cattr at;
    int field;
    struct str instr;
    int link;
    bool brk;
    int depth;
    struct xn *def;  // the style of paragraphs without one
    const struct pattr *cell;
    const struct tover *over;
    struct aside notes, sides;
    struct xml *fn[2], *fnr[2];  // footnotes, endnotes
    bool ref;                    // the note said where its number is
    struct xn *was;              // the paragraph before: its style, when entries of one style stand close
    u8 more, pmore;              // RM_*: as read last; of the style of the paragraph
    u8 framed;                   // a paragraph of a header in a frame: 1 left 2 in the middle 3 right
    struct xn **sec;             // all sections: what they say; where their paragraphs end
    int *secp, nsec, at_sec;
    long *secn;  // letters of each section
    bool hang;   // tables stick out to the left by the room beside their texts: files up to Word 2010
    bool band;   // in a header or footer: page numbers and so on are not text
};

static const char *rel_target(struct xml *rels, const char *id) {
    if (rels && id)
        for (struct xn *r = xk(rels->root, "Relationships/Relationship"); r; r = xnext(r)) {
            const char *i = xa(r, "Id");
            if (i && !strcmp(i, id)) return xa(r, "Target");
        }
    return NULL;
}

static const char *theme_font(struct dx *x, const char *which) {
    struct xn *f = x->theme ? xk(x->theme->root, "theme/themeElements/fontScheme") : NULL;
    f = xk(f, strncmp(which, "major", 5) ? "minorFont/latin" : "majorFont/latin");
    const char *n = xa(f, "typeface");
    return n && *n ? n : "Calibri";
}

static void read_rpr(struct dx *x, const struct xn *n, struct cattr *a) {
    bool pen = false;
    for (struct xn *k = n ? n->kid : NULL; k; k = k->next) {
        const char *t = k->name, *v;
        if (!t) continue;
        if (!strcmp(t, "rFonts")) {
            v = xa(k, "asciiTheme");
            const char *f = v ? theme_font(x, v) : xa(k, "ascii");
            if (!f) f = xa(k, "hAnsi");
            if (f && *f) a->font = rd_font(x->d, f);
        } else if (!strcmp(t, "sz")) a->size = CLAMP((int)xnum(k, "val", a->size), 4, 800);
        else if (!strcmp(t, "b")) a->fl = on(k) ? a->fl | C_BOLD : a->fl & ~C_BOLD;
        else if (!strcmp(t, "i")) a->fl = on(k) ? a->fl | C_ITALIC : a->fl & ~C_ITALIC;
        else if (!strcmp(t, "u")) a->fl = on(k) ? a->fl | C_UNDER : a->fl & ~C_UNDER;
        else if (!strcmp(t, "strike") || !strcmp(t, "dstrike")) a->fl = on(k) ? a->fl | C_STRIKE : a->fl & ~C_STRIKE;
        else if (!strcmp(t, "color")) a->col = hex_color(xa(k, "val"), 0);
        else if (!strcmp(t, "highlight")) {
            v = xa(k, "val");
            a->hi = 0;
            for (int i = 0; v && i < LEN(MARKERS); i++)
                if (!strcmp(v, MARKERS[i].n)) a->hi = RGB(MARKERS[i].c), pen = true;
        } else if (!strcmp(t, "shd")) {  // the marker lies on top of it
            if (!pen) a->hi = hex_color(xa(k, "fill"), a->hi);
        } else if (!strcmp(t, "caps")) x->more = on(k) ? x->more | RM_CAPS : x->more & ~RM_CAPS;
        else if (!strcmp(t, "vanish")) x->more = on(k) ? x->more | RM_HIDE : x->more & ~RM_HIDE;
        else if (!strcmp(t, "vertAlign")) {
            v = xa(k, "val");
            a->fl &= ~(C_SUPER | C_SUB);
            if (v && !strcmp(v, "superscript")) a->fl |= C_SUPER;
            if (v && !strcmp(v, "subscript")) a->fl |= C_SUB;
        }
    }
    if (a->col == RGB(0x000001) || a->col == RGB(0)) a->col = 0;
}

static bool x_own(const struct dx *x) { return !x->d->office; }

static void read_lvl(struct dx *x, struct dnum *u, const struct xn *l) {
    int k = CLAMP((int)xnum(l, "ilvl", 0) + u->base, 0, 8);
    const char *f = xa(xk(l, "numFmt"), "val"), *t = xa(xk(l, "lvlText"), "val");
    const struct xn *in = xk(l, "pPr/ind");
    if (in && x_own(x)) in = NULL;
    u->l[k].placed = in != NULL;
    u->l[k].left = clampf(xnum(in, "left", xnum(in, "start", 0)) / 20, -300, 400);
    u->l[k].first = xa(in, "hanging") ? -clampf(xnum(in, "hanging", 0) / 20, 0, 400)
                                      : clampf(xnum(in, "firstLine", 0) / 20, 0, 400);
    u->l[k].start = CLAMP((int)xnum(xk(l, "start"), "val", 1), 0, 60000);
    u->l[k].mark = u->l[k].checked = u->l[k].head = 0;
    if (!t) t = "";
    if (f && !strcmp(f, "none")) u->l[k].kind = LS_NONE;
    else if (!f || !strcmp(f, "bullet")) {
        int m = list_sign_of(t, k);
        u->l[k].kind = m < 0 ? LS_CHECK : LS_BULLET;
        u->l[k].checked = m == -2;
        u->l[k].mark = MAX(m, 0);
    } else {
        const char *a = strchr(t, '%'), *z = strrchr(t, '%');
        int kind = a != z ? NK_ALL : list_docx_kind(f),
            end = !z              ? NE_DOT
            : z[1] && z[2] == ')' ? a > t && a[-1] == '(' ? NE_BOTH : NE_PAREN
            : z[1] && z[2] == '.' ? NE_DOT
                                  : NE_NONE;
        u->l[k].kind = LS_NUMBER;
        u->l[k].mark = list_mark(kind, end, k, false);
        u->l[k].head = list_mark(kind, end, k, true);
    }
}

static struct dnum *num_of(struct dx *x, const char *id) {
    for (int i = 0; i < x->nnum; i++)
        if (!strcmp(x->num[i].id, id)) return &x->num[i];
    struct dnum u = { .id = id };
    for (int i = 0; i < 9; i++) u.l[i].kind = LS_BULLET, u.l[i].start = 1;
    struct xn *r = x->nums ? xk(x->nums->root, "numbering") : NULL, *n = xk(r, "num");
    while (n && strcmp(xa(n, "numId") ? xa(n, "numId") : "", id)) n = xnext(n);
    if (!n)
        for (int i = 0; i < 9; i++) u.l[i].kind = LS_NONE;  // a list that the file does not have
    const char *ab = xa(xk(n, "abstractNumId"), "val");
    struct xn *a = ab ? xk(r, "abstractNum") : NULL;
    while (a && strcmp(xa(a, "abstractNumId") ? xa(a, "abstractNumId") : "", ab)) a = xnext(a);
    const char *type = xa(xk(a, "multiLevelType"), "val");
    if (type && !strcmp(type, "singleLevel")) {
        struct xn *in = xk(a, "lvl/pPr/ind");
        u.base = CLAMP((int)lround(xnum(in, "left", xnum(in, "start", 360)) / 360) - 1, 0, 6);
    }
    for (struct xn *l = xk(a, "lvl"); l; l = xnext(l)) read_lvl(x, &u, l);
    for (struct xn *o = xk(n, "lvlOverride"); o; o = xnext(o)) {
        if (xk(o, "lvl")) read_lvl(x, &u, xk(o, "lvl"));
        if (xk(o, "startOverride"))
            u.l[CLAMP((int)xnum(o, "ilvl", 0) + u.base, 0, 8)].again =
                CLAMP((int)xnum(xk(o, "startOverride"), "val", 1), 1, 60000);
    }
    int k = 0;
    while (k < x->nlst && (!ab || strcmp(x->lst[k].abs, ab))) k++;
    if (k == x->nlst && k < 60000) {
        x->lst = realloc(x->lst, (k + 1) * sizeof(*x->lst));
        memset(&x->lst[k], 0, sizeof(*x->lst));
        x->lst[k].abs = ab ? ab : "";
        x->nlst++;
    }
    u.lst = k + 1;
    x->num = realloc(x->num, (x->nnum + 1) * sizeof(*x->num));
    x->num[x->nnum] = u;
    return &x->num[x->nnum++];
}

static void read_ppr(struct dx *x, const struct xn *n, struct look *l) {
    struct pattr *p = &l->p;
    for (struct xn *k = n ? n->kid : NULL; k; k = k->next) {
        const char *t = k->name, *v;
        if (!t) continue;
        if (!strcmp(t, "jc")) {
            v = xa(k, "val");
            p->align = !v                                        ? 0
                : !strcmp(v, "center")                           ? A_CENTER
                : !strcmp(v, "right") || !strcmp(v, "end")       ? A_RIGHT
                : !strcmp(v, "both") || !strcmp(v, "distribute") ? A_JUSTIFY
                                                                 : A_LEFT;
        } else if (!strcmp(t, "ind")) {
            double le = xnum(k, "left", xnum(k, "start", p->left * 20));
            float least = x_own(x) ? 0 : -300;
            p->left = clampf(le / 20, least, 400);
            p->right = clampf(xnum(k, "right", xnum(k, "end", p->right * 20)) / 20, least, 400);
            if (xa(k, "firstLine")) p->first = xnum(k, "firstLine", 0) / 20;
            if (xa(k, "hanging")) p->first = -xnum(k, "hanging", 0) / 20;
            p->first = clampf(p->first, x_own(x) ? -p->left : -300, 300);
        } else if (!strcmp(t, "spacing")) {
            p->before = clampf(xnum(k, "before", p->before * 20) / 20, 0, 200);
            p->after = clampf(xnum(k, "after", p->after * 20) / 20, 0, 200);
            v = xa(k, "lineRule");
            if (xa(k, "line")) {
                double q = xnum(k, "line", 240);
                p->line = !v || !strcmp(v, "auto") ? clampf(q / 240, 0.5f, 5) : 1;
                p->fix = !v || !strcmp(v, "auto") ? 0 : clampf(fabs(q) / 20, 1, 1500) * (strcmp(v, "exact") ? -1 : 1);
            }
        } else if (!strcmp(t, "numPr")) {
            const char *id = xa(xk(k, "numId"), "val");
            int lv = CLAMP((int)xnum(xk(k, "ilvl"), "val", 0), 0, 8);
            p->list = p->lst = p->mark = p->start = 0;
            if (id && strcmp(id, "0")) {
                const struct dnum *u = num_of(x, id);
                lv = MIN(lv + u->base, 8);
                p->list = u->l[lv].kind;
                p->checked = u->l[lv].checked;
                p->mark = l->outline ? u->l[lv].head : u->l[lv].mark;
                p->level = lv;
                if (p->list == LS_NUMBER) p->lst = u->lst;
                l->num = u - x->num + 1;
                if (u->l[lv].placed) p->left = u->l[lv].left, p->first = u->l[lv].first;
            }
        } else if (!strcmp(t, "tabs")) {
            for (struct xn *q = xk(k, "tab"); q; q = xnext(q)) {
                const char *le = xa(q, "leader");
                v = xa(q, "val") ? xa(q, "val") : "left";
                int how = !strcmp(v, "clear")                  ? -1
                    : !strcmp(v, "center")                     ? TS_CENTER
                    : !strcmp(v, "right") || !strcmp(v, "end") ? TS_RIGHT
                    : !strcmp(v, "decimal")                    ? TS_POINT
                                                               : TS_LEFT;
                int lead = !le                                          ? TL_NONE
                    : !strcmp(le, "dot") || !strcmp(le, "middleDot")    ? TL_DOTS
                    : !strcmp(le, "hyphen")                             ? TL_DASHES
                    : !strcmp(le, "underscore") || !strcmp(le, "heavy") ? TL_LINE
                                                                        : TL_NONE;
                double at = xnum(q, "pos", 0) / 20;
                if (at > 0 && at < 2000 && strcmp(v, "bar")) tab_put(p->tab, at, how, lead);
            }
        } else if (!strcmp(t, "pageBreakBefore")) p->page_break = on(k);
        else if (!strcmp(t, "keepNext")) p->keep = on(k) ? p->keep | KP_NEXT : p->keep & ~KP_NEXT;
        else if (!strcmp(t, "keepLines")) p->keep = on(k) ? p->keep | KP_LINES : p->keep & ~KP_LINES;
        else if (!strcmp(t, "widowControl")) p->keep = on(k) ? p->keep & ~KP_LONE : p->keep | KP_LONE;
        else if (!strcmp(t, "shd")) p->shade = hex_color(xa(k, "fill"), 0);
        else if (!strcmp(t, "outlineLvl")) l->outline = MIN(6, (int)xnum(k, "val", 8) + 1) % 7;
        else if (!strcmp(t, "pBdr")) {
            static const char *const W[][2] = { { "top" }, { "bottom" }, { "left", "start" }, { "right", "end" } };
            for (int i = 0; i < 4; i++) {
                const struct xn *e = xk(k, W[i][0]);
                if (!e && W[i][1]) e = xk(k, W[i][1]);
                if (!e) continue;
                v = xa(e, "val");
                p->edge &= ~(1 << i);
                if (!v || !strcmp(v, "nil") || !strcmp(v, "none")) continue;
                p->ewide = MAX(p->edge ? p->ewide : 0, CLAMP((int)lround(xnum(e, "sz", 4) / 2), 1, 48));
                p->eroom = MAX(p->edge ? p->eroom : 0, CLAMP((int)xnum(e, "space", 0), 0, 60));
                p->ecol = hex_color(xa(e, "color"), RGB(0x000001));
                p->edge |= 1 << i;
            }
        } else if (!strcmp(t, "framePr") && x->band) {
            v = xa(k, "xAlign");
            x->framed = !v                                   ? xnum(k, "x", 0) > 6000 ? 3 : 1
                : !strcmp(v, "left") || !strcmp(v, "inside") ? 1
                : !strcmp(v, "center")                       ? 2
                                                             : 3;
        } else if (!strcmp(t, "framePr") || !strcmp(t, "textboxTightWrap")) x->d->lost |= LOST_SHAPES;
    }
}

static struct xn *style_node(struct dx *x, const char *id) {
    if (x->styles && id)
        for (struct xn *s = xk(x->styles->root, "styles/style"); s; s = xnext(s)) {
            const char *i = xa(s, "styleId");
            if (i && !strcmp(i, id)) return s;
        }
    return NULL;
}

static struct xn *style_says(struct dx *x, struct xn *s, const char *what) {  // it or the style it is based on
    for (int i = 0; s && i < 12; i++) {
        struct xn *k = xk(xk(s, "pPr"), what);
        if (k) return k;
        s = style_node(x, xa(xk(s, "basedOn"), "val"));
    }
    return NULL;
}

static void style_look(struct dx *x, const char *id, struct look *l, int depth) {
    struct xn *s = style_node(x, id);
    if (!s || depth > 12) return;
    style_look(x, xa(xk(s, "basedOn"), "val"), l, depth + 1);
    read_rpr(x, xk(s, "rPr"), &l->c);
    read_ppr(x, xk(s, "pPr"), l);
}

static int style_of(struct dx *x, const char *id) {  // number of the style in the document, read when it is used first
    for (int i = 0; i < x->nmap; i++)
        if (id ? x->map[i].id && !strcmp(x->map[i].id, id) : !x->map[i].id)
            return x->pmore = x->map[i].more, x->map[i].to;
    x->more = 0;
    struct xn *s = style_node(x, id);
    const char *name = xa(xk(s, "name"), "val");
    int to = -1;
    char low[40] = "";
    for (int i = 0; name && name[i] && i < 39; i++) low[i] = tolower(name[i]), low[i + 1] = 0;
    for (int i = 0; i < S_FIXED; i++)
        if (!strcmp(low, FIXED[i])) to = i;
    if (!strcmp(low, "html preformatted") || !strcmp(low, "source code")) to = S_CODE;
    if (!strcmp(low, "intense quote")) to = S_QUOTE;
    if (!strcmp(low, "list paragraph") || !strcmp(low, "body text") || !strcmp(low, "no spacing") || !name)
        to = !id || !name ? 0 : -1;
    struct look l = { x->base, x->pbase, 0 };
    if (s) style_look(x, id, &l, 0);
    l.p.page_break = 0;
    l.p.checked = 0;
    l.p.rule = 0;
    if (!l.outline || l.p.list != LS_NUMBER) {
        if (l.p.list) l.p.left = l.p.first = 0;  // of its list
        l.p.list = l.p.level = l.p.lst = l.p.mark = 0;
    }
    if (to < 0) {
        if (x->d->nst < LEN(x->d->st)) {
            to = x->d->nst++;
            memset(&x->d->st[to], 0, sizeof(x->d->st[0]));
            snprintf(x->d->st[to].name, sizeof(x->d->st[0].name), "%s", name);
            x->d->st[to].next = to;
        } else to = 0;
    }
    struct rstyle *r = &x->d->st[to];
    if (s || !to) {
        r->c = l.c;
        r->p = l.p;
        if (l.outline) r->outline = l.outline;
    }
    x->pmore = x->more;
    if (x->nmap < LEN(x->map)) {
        x->map[x->nmap].id = s ? xa(s, "styleId") : id, x->map[x->nmap].more = x->more;
        if (s || !id || !x->band) x->map[x->nmap++].to = to;  // the words of a header are gone after it
    }
    return to;
}

static void push_cur(struct dx *x) {
    if (x->cur) {
        struct pattr *a = &x->cur->a;
        if (a->rule == 2) a->rule = x->cur->n ? 0 : 1;
        if (!x->cur->n && x_own(x) && (a->edge == EDGE_BOTTOM || a->edge == EDGE_TOP)) a->rule = 1, a->edge = 0;
        rd_push(x->d, x->cur);
        x->cur = NULL;
    }
}

static void split_cur(struct dx *x, bool page_) {
    struct para *p = x->cur;
    if (!p) return;
    struct para *q = rp_new(x->d, p->a.style);
    q->a = p->a;
    q->a.page_break = page_;
    q->r[0].a = x->at;
    if (!p->n && page_ && !p->a.tbl) {
        p->a.page_break = 1;
        rp_free(q);
        return;
    }
    push_cur(x);
    x->cur = q;
}

static void add_pic(struct dx *x, const char *id, double w, double h, const char *alt) {
    const char *t = rel_target(x->rels, id);
    if (!t) return;
    char p[300];
    snprintf(p, sizeof(p), "%s%s", *t == '/' ? "" : "word/", t);
    size_t n;
    char *b = zip_get(x->z, p, &n);
    if (!b) return;
    int k = rd_pic(x->d, b, n, file_ext(p), clampf(w, 0, 2000), clampf(h, 0, 2000));
    free(b);
    if (!k) {
        x->d->lost |= LOST_SHAPES;
        return;
    }
    if (alt && *alt) x->d->pic[k - 1].alt = strdup(alt);
    struct cattr a = x->at;
    a.pic = k;
    a.link = 0;
    rp_add(x->cur, "\xEF\xBF\xBC", 3, a);
}

static struct xn *deep(struct xn *n, const char *name, int depth) {
    if (depth > 40) return NULL;
    for (struct xn *k = n ? n->kid : NULL; k; k = k->next) {
        if (k->name && !strcmp(k->name, name)) return k;
        struct xn *r = deep(k, name, depth + 1);
        if (r) return r;
    }
    return NULL;
}

static int every(struct xn *n, const char *name, struct xn **o, int max,
    int depth) {  // all with this name, but not those inside text boxes
    int k = 0;
    for (struct xn *q = n ? n->kid : NULL; q && k < max && depth < 40; q = q->next) {
        if (!q->name) continue;
        if (!strcmp(q->name, name)) o[k++] = q;
        else if (strcmp(q->name, "txbxContent")) k += every(q, name, o + k, max - k, depth + 1);
    }
    return k;
}

static void blocks(struct dx *x, struct xn *n, const struct pattr *cell, int depth);

struct mid {  // where a paragraph was left for a note or a box
    struct para *cur;
    struct cattr at;
    int field, link;
    bool brk;
    const struct pattr *cell;
    const struct tover *over;
    struct xn *was;
    u8 pmore;
};

static struct mid leave(struct dx *x) {
    struct mid m = { x->cur, x->at, x->field, x->link, x->brk, x->cell, x->over, x->was, x->pmore };
    x->cur = NULL;
    x->field = x->link = 0;
    x->brk = false;
    return m;
}

static void enter(struct dx *x, struct mid m) {
    x->cur = m.cur;
    x->at = m.at;
    x->field = m.field;
    x->link = m.link;
    x->brk = m.brk;
    x->cell = m.cell;
    x->over = m.over;
    x->was = m.was;
    x->pmore = m.pmore;
}

static void read_note(
    struct dx *x, const char *id, bool end, bool own) {  // own: with a sign that is in the text already
    static const char *const F[] = { "word/footnotes.xml", "word/endnotes.xml" };
    if (!x->fn[end]) {
        x->fn[end] = zip_xml(x->z, F[end]);
        x->fnr[end] = x->fn[end] ? rels_for(x->z, F[end]) : NULL;
    }
    struct xn *n = x->fn[end] ? xk(x->fn[end]->root, end ? "endnotes/endnote" : "footnotes/footnote") : NULL;
    while (n && (!id || !xa(n, "id") || strcmp(xa(n, "id"), id))) n = xnext(n);
    x->d->lost |= LOST_NOTES;
    if (!n || x->notes.count > 5000) return;
    char no[12];
    snprintf(no, sizeof(no), "%d", ++x->notes.count);
    struct cattr a = x->at;
    a.fl |= C_SUPER;
    if (own) x->notes.count--;
    else rp_add(x->cur, no, strlen(no), a);
    struct mid m = leave(x);
    struct xml *rels = x->rels;
    int from = x->d->np;
    x->rels = x->fnr[end];
    x->ref = own;
    x->over = NULL;
    blocks(x, n, NULL, 5);
    x->rels = rels;
    if (!x->ref && x->d->np > from) note_mark(x->d->p[from], no);
    aside_take(x->d, &x->notes, from);
    enter(x, m);
}

static bool read_chart(struct dx *x, const char *id, double w, double h) {  // as a picture
    const char *t = rel_target(x->rels, id);
    size_t n;
    char *s = t ? zip_get(x->z, sfmt("%s%s", *t == '/' ? "" : "word/", t + (*t == '/')), &n) : NULL;
    if (!s) return false;
    struct book *b = bk_new();
    struct chart *k = chart_read(s, n, b);
    free(s);
    int g = 0;
    if (k) {
        bk_ready(b);
        bool plain = !k->own[0] && x->theme;
        for (int i = 0; i < 8 && plain; i++) {
            color c = hex_color(
                xa(xk(x->theme->root, sfmt("theme/themeElements/clrScheme/accent%d/srgbClr", i % 6 + 1)), "val"),
                RGB(0x4472C4));
            k->own[i] = i < 6 ? c : mix(c, RGB(0), 0.4f);
        }
        w = w > 20 ? MIN(w, 1500) : 400;
        h = h > 20 ? MIN(h, 1500) : 240;
        size_t m;
        u8 *png = chart_png(b, k, w, h, &m);
        if (png) g = rd_pic(x->d, png, m, "png", w, h);
        free(png);
        chart_drop(k);
    }
    bk_free(b);
    if (!g) return false;
    struct cattr a = x->at;
    a.pic = g;
    a.link = 0;
    rp_add(x->cur, "\xEF\xBF\xBC", 3, a);
    x->d->lost |= LOST_SHAPES;
    return true;
}

static bool read_diagram(struct dx *x, const char *id) {  // its words as a list
    const char *t = rel_target(x->rels, id);
    struct xml *q = t ? zip_xml(x->z, sfmt("%s%s", *t == '/' ? "" : "word/", t + (*t == '/'))) : NULL;
    int from = x->d->np;
    for (struct xn *k = q ? xk(q->root, "dataModel/ptLst/pt") : NULL; k; k = xnext(k)) {
        struct str s = { 0 };
        for (struct xn *p = xk(k, "t/p"); p; p = xnext(p)) {
            if (s.n) put(&s, " ", 1);
            for (struct xn *r = xk(p, "r"); r; r = xnext(r)) xtext(xk(r, "t"), &s);
        }
        if (s.n) {
            struct para *p = rp_new(x->d, 0);
            p->a.list = LS_BULLET;
            rp_add(p, s.b, s.n, p->r[0].a);
            rd_push(x->d, p);
        }
        free(s.b);
    }
    xml_free(q);
    bool any = x->d->np > from;
    aside_take(x->d, &x->sides, from);
    x->d->lost |= LOST_SHAPES;
    return any;
}

static void graphic(
    struct dx *x, struct xn *c) {  // w:drawing, w:pict, w:object: pictures and charts here, text boxes below
    struct xn *q[64];
    bool some = false;
    struct xn *ex = deep(c, "extent", 0);
    double w = xnum(ex, "cx", 0) / 12700, h = xnum(ex, "cy", 0) / 12700;
    int n = every(c, "blip", q, 64, 0);
    for (int i = 0; i < n; i++) {
        double pw = w, ph = h;
        if (n > 1) {
            struct xn *f = q[i];
            while (f && f->name && strcmp(f->name, "pic")) f = f->up;
            struct xn *e = xk(f, "spPr/xfrm/ext");
            pw = MIN(xnum(e, "cx", 0) / 12700, w > 0 ? w : 1e9);
            ph = MIN(xnum(e, "cy", 0) / 12700, h > 0 ? h : 1e9);
        }
        if (xa(q[i], "r:embed")) {
            add_pic(x, xa(q[i], "r:embed"), pw, ph, xa(deep(c, "docPr", 0), "descr"));
            some = true;
        }
    }
    n = every(c, "chart", q, 64, 0);
    for (int i = 0; i < n; i++)
        if (xa(q[i], "r:id")) some |= read_chart(x, xa(q[i], "r:id"), w, h);
    n = every(c, "relIds", q, 64, 0);
    for (int i = 0; i < n; i++)
        if (xa(q[i], "r:dm")) some |= read_diagram(x, xa(q[i], "r:dm"));
    n = every(c, "imagedata", q, 64, 0);
    for (int i = 0; i < n; i++) {
        const char *st = xa(q[i]->up, "style"), *pw = st ? strstr(st, "width:") : NULL,
                   *ph = st ? strstr(st, "height:") : NULL;
        add_pic(x, xa(q[i], "r:id"), pw ? len_pt(pw + 6, 0) : 0, ph ? len_pt(ph + 7, 0) : 0, xa(q[i]->up, "alt"));
        some = true;
    }
    n = every(c, "txbxContent", q, 64, 0);
    for (int i = 0; i < n; i++) {
        struct mid m = leave(x);
        int from = x->d->np;
        x->over = NULL;
        blocks(x, q[i], m.cell, 5);
        aside_take(x->d, &x->sides, from);
        enter(x, m);
        some = true;
    }
    n = every(c, "rect", q, 1, 0);
    if (n && xa(q[0], "hr")) {
        x->cur->a.rule = 2;
        some = true;
    }
    if (!some) x->d->lost |= LOST_SHAPES;
}

static const char *band_word(const char *code) {  // what a field stands for in a header or footer
    if (!code) return NULL;
    while (*code == ' ') code++;
    int n = strcspn(code, " \\\t");
#define WORD(w) (n == (int)strlen(w) && !strncasecmp(code, w, n))
    return WORD("PAGE")                                    ? "{page}"
        : WORD("NUMPAGES") || WORD("SECTIONPAGES")         ? "{pages}"
        : WORD("TITLE")                                    ? "{title}"
        : WORD("DATE") || WORD("TIME") || WORD("SAVEDATE") ? "{date}"
                                                           : NULL;
#undef WORD
}

static void runs(struct dx *x, struct xn *n, struct cattr base) {
    if (++x->depth > 60) {
        x->depth--;
        return;
    }
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "r")) {
            struct cattr a = base;
            struct xn *pr = xk(k, "rPr");
            x->more = x->pmore;
            const char *cs = xa(xk(pr, "rStyle"), "val");
            if (cs) {
                struct look l = { a, { 0 }, 0 };
                style_look(x, cs, &l, 0);
                a = l.c;
            }
            read_rpr(x, pr, &a);
            u8 more = x->more;
            a.link = x->link;
            a.pic = 0;
            x->at = a;
            for (struct xn *c = k->kid; c; c = c->next) {
                const char *w = c->name;
                if (!w) continue;
                bool hidden = x->field == 1 || x->field == 3;
                if (more & RM_HIDE && strcmp(w, "fldChar") && strcmp(w, "instrText")) continue;
                if (!strcmp(w, "t")) {
                    struct str s = { 0 };
                    xtext(c, &s);
                    if (s.n && !hidden) {
                        for (size_t i = 0; i < s.n; i++)
                            if (s.b[i] == '\n' || s.b[i] == '\r' || s.b[i] == '\t') s.b[i] = ' ';
                        if (more & RM_CAPS) {
                            struct str big = { 0 };
                            char u[8];
                            u32 cp;
                            for (int i = 0, l; i < (int)s.n && (l = utf8_get(s.b + i, &cp)) > 0; i += l)
                                put(&big, u, utf8_put(u, cp == 0xDF ? cp : upper_cp(cp)));
                            free(s.b);
                            s = big;
                        }
                        rp_add(x->cur, s.b, s.n, a);
                    }
                    free(s.b);
                } else if (!strcmp(w, "tab")) rp_add(x->cur, "\t", 1, a);
                else if (!strcmp(w, "ptab")) {  // to the middle or the end of the line, wherever that is
                    const char *al = xa(k, "alignment");
                    bool c = al && !strcmp(al, "center");
                    if (al && strcmp(al, "left") && !x->cur->a.tbl)
                        tab_put(x->cur->a.tab, c ? 225 : 2000, c ? TS_CENTER : TS_RIGHT, 0);
                    rp_add(x->cur, "\t", 1, a);
                } else if (!strcmp(w, "noBreakHyphen")) rp_add(x->cur, "\xE2\x80\x91", 3, a);
                else if (!strcmp(w, "cr")) rp_add(x->cur, "\v", 1, a);
                else if (!strcmp(w, "br")) {
                    const char *ty = xa(c, "type");
                    if (ty && !strcmp(ty, "page")) split_cur(x, true);
                    else rp_add(x->cur, "\v", 1, a);
                } else if (!strcmp(w, "sym")) {
                    const char *v = xa(c, "char");
                    u32 cp = v ? strtoul(v, NULL, 16) : 0;
                    char b[8];
                    struct cattr s = a;
                    if (xa(c, "font")) s.font = rd_font(x->d, xa(c, "font"));
                    if (cp && cp < 0x10000) rp_add(x->cur, b, utf8_put(b, cp), s);  // see signs_tidy()
                } else if (!strcmp(w, "drawing") || !strcmp(w, "pict") || !strcmp(w, "object")) graphic(x, c);
                else if (!strcmp(w, "AlternateContent")) {
                    struct xn *g = xk(c, "Choice");
                    if (!g) g = xk(c, "Fallback");
                    if (g) graphic(x, g);
                } else if (!strcmp(w, "footnoteReference") || !strcmp(w, "endnoteReference"))
                    read_note(
                        x, xa(c, "id"), *w == 'e', xa(c, "customMarkFollows") && *xa(c, "customMarkFollows") != '0');
                else if (!strcmp(w, "footnoteRef") || !strcmp(w, "endnoteRef")) {
                    char no[12];
                    snprintf(no, sizeof(no), "%d", x->notes.count);
                    struct cattr s = a;
                    s.fl |= C_SUPER;
                    rp_add(x->cur, no, strlen(no), s);
                    x->ref = true;
                } else if (!strcmp(w, "commentReference")) x->d->lost |= LOST_COMMENTS;
                else if (!strcmp(w, "fldChar")) {
                    const char *ty = xa(c, "fldCharType");
                    if (ty && !strcmp(ty, "begin")) {
                        x->field = 1;
                        x->instr.n = 0;
                        put(&x->instr, "", 0);
                    } else if (ty && !strcmp(ty, "separate") && x->band && x->field == 1 && band_word(x->instr.b)) {
                        rp_add(x->cur, band_word(x->instr.b), strlen(band_word(x->instr.b)), a);
                        x->field = 3;
                    } else if (ty && !strcmp(ty, "separate")) {
                        x->field = 2;
                        const char *u = x->instr.b ? strstr(x->instr.b, "HYPERLINK \"") : NULL;
                        if (u) {
                            u += 11;
                            char b[1000];
                            snprintf(b, sizeof(b), "%.*s", (int)MIN(strcspn(u, "\""), 990), u);
                            x->link = rd_link(x->d, b);
                        } else if (x->instr.b && !strstr(x->instr.b, "HYPERLINK")) x->d->lost |= LOST_FIELDS;
                    } else {
                        if (x->band && x->field == 1 && band_word(x->instr.b))
                            rp_add(x->cur, band_word(x->instr.b), strlen(band_word(x->instr.b)), a);
                        if (x->field) x->link = 0;
                        x->field = 0;
                    }
                } else if (!strcmp(w, "instrText")) {
                    struct str s = { 0 };
                    xtext(c, &s);
                    if (s.n) put(&x->instr, s.b, s.n);
                    free(s.b);
                }
            }
        } else if (!strcmp(t, "hyperlink")) {
            int was = x->link;
            const char *u = rel_target(x->rels, xa(k, "r:id")), *an = xa(k, "anchor");
            x->link = u ? rd_link(x->d, u) : an ? 0 : 0;
            runs(x, k, base);
            x->link = was;
        } else if (!strcmp(t, "ins") || !strcmp(t, "moveTo")) {
            x->d->lost |= LOST_CHANGES;
            runs(x, k, base);
        } else if (!strcmp(t, "del") || !strcmp(t, "moveFrom")) x->d->lost |= LOST_CHANGES;
        else if (!strcmp(t, "fldSimple") && x->band && band_word(xa(k, "instr"))) {
            struct cattr a = base;
            read_rpr(x, xk(k, "r/rPr"), &a);
            rp_add(x->cur, band_word(xa(k, "instr")), strlen(band_word(xa(k, "instr"))), a);
        } else if (!strcmp(t, "fldSimple")) {
            x->d->lost |= LOST_FIELDS;
            runs(x, k, base);
        } else if (!strcmp(t, "sdt")) {
            struct xn *c = xk(k, "sdtContent");
            if (c) runs(x, c, base);
        } else if (!strcmp(t, "smartTag") || !strcmp(t, "customXml") || !strcmp(t, "dir") || !strcmp(t, "bdo"))
            runs(x, k, base);
        else if (!strcmp(t, "oMath") || !strcmp(t, "oMathPara")) {
            struct str s = { 0 };
            xtext(k, &s);
            if (s.n) rp_add(x->cur, s.b, s.n, base);
            free(s.b);
            x->d->lost |= LOST_SHAPES;
        }
    }
    x->depth--;
}

static void read_p(struct dx *x, struct xn *n, const struct pattr *cell) {
    struct xn *pr = xk(n, "pPr");
    int s = style_of(x, xa(xk(pr, "pStyle"), "val")), hops = 0;
    struct look l = { x->d->st[s].c, x->d->st[s].p, x->d->st[s].outline };
    struct xn *sid = style_node(x, xa(xk(pr, "pStyle"), "val"));
    if (!sid) sid = x->def;
    struct cattr base = l.c;
    const struct tover *o = x->over;
    if (o) {  // the style of the table lies below that of the paragraph
        base.fl |= o->c.fl;
        if (o->c.col && !base.col) base.col = o->c.col;
        if (o->size && !s && !xk(x->def, "rPr/sz")) base.size = o->c.size;
        if (o->font && !s && !xk(x->def, "rPr/rFonts")) base.font = o->c.font;
        if (o->space && !style_says(x, sid, "spacing"))
            l.p.before = o->l.p.before, l.p.after = o->l.p.after, l.p.line = o->l.p.line, l.p.fix = o->l.p.fix;
        if (o->align && !style_says(x, sid, "jc")) l.p.align = o->l.p.align;
    }
    struct xn *sn = NULL,
              *si = NULL;  // the list of the style; an indent of the same style or of one based on it counts more
    for (struct xn *q = sid; q && !sn;
        q = q == style_node(x, xa(xk(q, "basedOn"), "val")) ? NULL : style_node(x, xa(xk(q, "basedOn"), "val"))) {
        if (!si) si = xk(q, "pPr/ind");
        sn = xk(q, "pPr/numPr");
        if (++hops > 12) break;
    }
    if (sn && !xk(pr, "numPr") && !x->d->st[s].outline) {
        struct look q = l;
        read_ppr(x, sn->up, &q);
        if (si && si->up != sn->up) read_ppr(x, si->up, &q);
        l.p.left = q.p.left, l.p.first = q.p.first, l.p.right = q.p.right;
    }
    x->framed = 0;
    read_ppr(x, pr, &l);
    struct para *p = rp_new(x->d, s);
    p->a = l.p;
    p->a.style = s;
    int side = x->sides.n;
    struct xn *cx = xk(pr, "contextualSpacing");
    if (!cx) cx = style_says(x, sid, "contextualSpacing");
    if (cx && on(cx) && sid) {
        struct para *q = x->d->np ? x->d->p[x->d->np - 1] : NULL;
        if (q && x->was == sid && q->a.tbl == (cell ? cell->tbl : 0) &&
            (!cell || (q->a.row == cell->row && q->a.col == cell->col)))
            q->a.after = p->a.before = 0;
        x->was = sid;
    } else x->was = NULL;
    if (!xk(pr, "numPr") && sn) {
        struct look q = { x->base, x->pbase, 0 };
        read_ppr(x, sn->up, &q);
        if (!x->d->st[s].outline) {
            p->a.list = q.p.list;
            p->a.level = q.p.level;
            p->a.lst = q.p.lst;
            p->a.mark = q.p.mark;
            p->a.checked = q.p.checked;
        }
        l.num = q.num;
    }
    if (p->a.list && x->d->st[s].outline && (p->a.list != LS_NUMBER || cell)) p->a.list = 0;
    if (p->a.list == LS_NUMBER && p->a.lst && p->a.lst <= x->nlst) {  // the first entry says where the list starts
        bool *used = x->lst[p->a.lst - 1].used;
        int lv = p->a.level;
        struct dnum *u = l.num ? &x->num[l.num - 1] : NULL;
        if (u && u->l[lv].again) {
            if (used[lv] || u->l[lv].again != 1) p->a.start = u->l[lv].again;
            for (int i = 0; i <= lv; i++) u->l[i].again = 0;
        } else if (u && !used[lv] && u->l[lv].start != 1) p->a.start = u->l[lv].start;
        used[lv] = true;
        for (int i = lv + 1; i < 9; i++) used[i] = false;
    }
    if (p->a.list && x_own(x)) {
        p->a.left = p->a.first = 0;
        if (p->a.after == 3) p->a.after = MAX(3, x->d->st[s].p.after);
    } else if (p->a.list) {  // the sign stands where the first line begins, its text at the left indent
        if (p->a.first < 0) p->a.hang = -p->a.first;
        else if (x->d->st[s].outline) p->a.left += p->a.first;
        else p->a.hang = 18, p->a.left += p->a.first + 18;
        p->a.first = 0;
    }
    if (x->framed) p->a.page_break = 1 + x->framed;  // see band_take()
    if (x->brk) {
        p->a.page_break = 1;
        x->brk = false;
    }
    if (cell) {  // a break stands in front of the whole table
        rp_cell(p, cell);
        p->a.page_break &= !cell->row && !cell->col && !(x->d->np && x->d->p[x->d->np - 1]->a.tbl == cell->tbl);
    }
    struct cattr mark = base;
    read_rpr(x, xk(pr, "rPr"), &mark);
    p->r[0].a = mark;
    x->cur = p;
    x->cell = cell;
    x->at = base;
    runs(x, n, base);
    struct xn *sec = xk(pr, "sectPr");
    if (sec) {
        while (x->at_sec < x->nsec && x->sec[x->at_sec] != sec) x->at_sec++;
        const char *ty =
            xa(xk(x->at_sec + 1 < x->nsec ? x->sec[x->at_sec + 1] : sec, "type"), "val");  // how the next one begins
        if (!ty || strcmp(ty, "continuous")) x->brk = true;
        if (xnum(xk(sec, "cols"), "num", 1) > 1) x->d->lost |= LOST_COLUMNS;
    }
    if (x->sides.n > side && !x->cur->n && !cell) {  // nothing but the box
        rp_free(x->cur);
        x->cur = NULL;
    }
    push_cur(x);
    if (sec && x->at_sec < x->nsec) x->secp[x->at_sec] = x->d->np;
    if (x->sides.n > side) x->was = NULL;
    aside_put(x->d, &x->sides, side);
}

// ---- the styles of tables ----
struct tstyle {
    struct xn *s[8];                // the one the others are based on first
    int n, rows, cols, by, across;  // by, across: rows and columns of a band
    bool top, bottom, left, right, hband, vband;
};

static void tstyle_of(struct dx *x, struct xn *pr, struct tstyle *t) {
    struct xn *s = style_node(x, xa(xk(pr, "tblStyle"), "val"));
    *t = (struct tstyle){ .by = 1, .across = 1 };
    struct xn *up[8];
    while (s && t->n < 8) {
        up[t->n++] = s;
        s = style_node(x, xa(xk(s, "basedOn"), "val"));
    }
    for (int i = 0; i < t->n; i++) {
        t->s[i] = up[t->n - 1 - i];
        t->by = CLAMP((int)xnum(xk(t->s[i], "tblPr/tblStyleRowBandSize"), "val", t->by), 1, 100);
        t->across = CLAMP((int)xnum(xk(t->s[i], "tblPr/tblStyleColBandSize"), "val", t->across), 1, 100);
    }
    struct xn *k = xk(pr, "tblLook");
    const char *v = xa(k, "val");
    u32 bits = v ? strtoul(v, NULL, 16) : 0x04A0;
#define LOOK(name, bit) (xa(k, name) ? strcmp(xa(k, name), "0") && strcmp(xa(k, name), "false") : (bits & (bit)) != 0)
    t->top = LOOK("firstRow", 0x20);
    t->bottom = LOOK("lastRow", 0x40);
    t->left = LOOK("firstColumn", 0x80);
    t->right = LOOK("lastColumn", 0x100);
    t->hband = !LOOK("noHBand", 0x200);
    t->vband = !LOOK("noVBand", 0x400);
#undef LOOK
}

// Borders between the cells or around them: their colour, SOFT without one, or 0
#define SOFT 1
static color line_col(const struct xn *e) {
    const char *v = xa(e, "val");
    if (!v || !strcmp(v, "nil") || !strcmp(v, "none")) return 0;
    if (xa(e, "color") && !strcmp(xa(e, "color"), "auto")) return RGB(0x000001);
    color c = hex_color(xa(e, "color"), SOFT);
    return c == RGB(0xB0B5C0) ? SOFT : c;
}

static color lined_by(const struct xn *b, bool all) {
    static const char *const W[] = { "insideH", "insideV", "left", "start", "right", "end", "top", "bottom" };
    for (int i = 0; b && i < (all ? 8 : 4); i++) {
        color c = line_col(xk(b, W[i]));
        if (c) return c;
    }
    return 0;
}

static bool tstyle_put(struct dx *x, const struct tstyle *t, const char *type, struct tover *o) {
    bool any = false;
    for (int i = 0; i < t->n; i++) {
        struct xn *q = t->s[i];
        if (type)
            for (q = xk(q, "tblStylePr"); q && strcmp(xa(q, "type") ? xa(q, "type") : "", type); q = xnext(q)) {}
        if (!q) continue;
        any |= type != NULL;
        struct xn *r = xk(q, "rPr"), *p = xk(q, "pPr"), *sh = xk(q, "tcPr/shd");
        read_rpr(x, r, &o->c);
        o->size |= xk(r, "sz") != NULL;
        o->font |= xk(r, "rFonts") != NULL;
        read_ppr(x, p, &o->l);
        o->space |= xk(p, "spacing") != NULL;
        o->align |= xk(p, "jc") != NULL;
        if (sh) o->shade = hex_color(xa(sh, "fill"), 0);
        color c = lined_by(xk(q, "tblPr/tblBorders"), false);
        if (!c) c = lined_by(xk(q, "tcPr/tcBorders"), false);
        if (c) o->lines = c;
    }
    return any;
}

static struct tover tstyle_cell(struct dx *x, const struct tstyle *t, int row, int col, int span) {
    struct tover o = { .c = { .size = x->base.size }, .l = { x->base, x->pbase, 0 } };
    if (!t->n) return o;
    bool top = t->top && !row, bottom = t->bottom && row == t->rows - 1 && row, left = t->left && !col,
         right = t->right && col + span >= t->cols && col;
    tstyle_put(x, t, NULL, &o);
    tstyle_put(x, t, "wholeTable", &o);
    if (t->vband && !left && !right) tstyle_put(x, t, (col - t->left) / t->across & 1 ? "band2Vert" : "band1Vert", &o);
    if (t->hband && !top && !bottom) tstyle_put(x, t, (row - t->top) / t->by & 1 ? "band2Horz" : "band1Horz", &o);
    if (left) tstyle_put(x, t, "firstCol", &o);
    if (right) tstyle_put(x, t, "lastCol", &o);
    if (top) tstyle_put(x, t, "firstRow", &o);
    if (bottom) tstyle_put(x, t, "lastRow", &o);
    if (top && left) tstyle_put(x, t, "nwCell", &o);
    if (top && right) tstyle_put(x, t, "neCell", &o);
    if (bottom && left) tstyle_put(x, t, "swCell", &o);
    if (bottom && right) tstyle_put(x, t, "seCell", &o);
    return o;
}

static void read_tbl(struct dx *x, struct xn *n) {
    struct rtable *t = rd_table(x->d, 0);
    u32 id = t->id;
    float w[32];
    int cols = 0;
    for (struct xn *g = xk(n, "tblGrid/gridCol"); g && cols < 32; g = xnext(g))
        w[cols++] = clampf(xnum(g, "w", 1440) / 20, 3, 1500);
    struct xn *pr = xk(n, "tblPr"), *b = xk(pr, "tblBorders");
    const char *st = xa(xk(pr, "tblStyle"), "val");
    struct tstyle ts;
    tstyle_of(x, pr, &ts);
    ts.cols = cols;
    for (struct xn *r = xk(n, "tr"); r; r = xnext(r)) ts.rows++;
    color lines = b ? lined_by(b, true) : st && strcmp(st, "TableNormal") && !ts.n ? SOFT : 0;
    int row = 0;
    for (struct xn *r = xk(n, "tr"); r && row < 5000; r = xnext(r), row++) {
        int col = (int)clampf(xnum(xk(r, "trPr/gridBefore"), "val", 0), 0, 31);
        bool head = xk(r, "trPr/tblHeader") != NULL;
        const struct xn *hi = xk(r, "trPr/trHeight");
        int high =
            xa(hi, "hRule") && !strcmp(xa(hi, "hRule"), "auto") ? 0 : (int)clampf(xnum(hi, "val", 0) / 10, 0, 6000);
        for (struct xn *c = xk(r, "tc"); c && col < 32; c = xnext(c)) {
            struct xn *cp = xk(c, "tcPr");
            int span = CLAMP((int)xnum(xk(cp, "gridSpan"), "val", 1), 1, 32 - col);
            struct pattr a = { .tbl = id,
                .row = row,
                .col = col,
                .span = span,
                .head = head,
                .high = high,
                .shade = hex_color(xa(xk(cp, "shd"), "fill"), 0) };
            const char *va = xa(xk(cp, "vAlign"), "val");
            a.va = !va ? VC_TOP : !strcmp(va, "center") ? VC_MIDDLE : !strcmp(va, "bottom") ? VC_BOTTOM : VC_TOP;
            struct tover o = tstyle_cell(x, &ts, row, col, span);
            if (!xk(cp, "shd")) a.shade = o.shade;
            if (!b && o.lines && (!lines || lines == SOFT)) lines = o.lines;
            if (!row && ts.top && !head) {
                struct tover q = { 0 };
                a.head = tstyle_put(x, &ts, "firstRow", &q);
            }
            struct xn *vm = xk(cp, "vMerge");
            if (vm && !(xa(vm, "val") && !strcmp(xa(vm, "val"), "restart"))) a.vjoin = 1;
            for (struct xn *q = !b && !lines ? xk(cp, "tcBorders") : NULL, *e = q ? q->kid : NULL; e && !lines;
                e = e->next)
                lines = line_col(e);
            if (col + span > cols) {
                for (int i = cols; i < col + span; i++)
                    w[i] = clampf(xnum(xk(cp, "tcW"), "w", 1440) / 20 / span, 12, 1500);
                cols = col + span;
            }
            int was = x->d->np;
            const struct tover *above = x->over;
            x->over = ts.n ? &o : NULL;
            blocks(x, c, &a, 1);
            x->over = above;
            if (x->d->np == was) {
                struct para *p = rp_new(x->d, 0);
                p->a.tbl = id;
                p->a.row = row;
                p->a.col = col;
                p->a.span = span;
                p->a.vjoin = a.vjoin;
                p->a.shade = a.shade;
                p->a.high = high, p->a.va = a.va;
                rd_push(x->d, p);
            }
            col += span;
        }
    }
    t = rd_table(x->d, id);
    if (t) {
        t->ncol = MAX(1, cols);
        memcpy(t->w, w, cols * sizeof(float));
        if (!cols) t->w[0] = 100;
        t->lines = lines != 0;
        t->grid = lines == SOFT ? 0 : lines;
        t->pad = clampf(xnum(xk(pr, "tblCellMar/top"), "w", 0) / 20, 0, 40);
        const struct xn *m = xk(pr, "tblCellMar/left"), *in = xk(pr, "tblInd");
        t->side = clampf(xnum(m ? m : xk(pr, "tblCellMar/start"), "w", 108) / 20, 0, 60);
        const char *jc = xa(xk(pr, "jc"), "val");
        t->at = !jc                                      ? A_LEFT
            : !strcmp(jc, "center")                      ? A_CENTER
            : !strcmp(jc, "right") || !strcmp(jc, "end") ? A_RIGHT
                                                         : A_LEFT;
        if (!t->at)
            t->left = clampf(
                (xa(in, "type") && strcmp(xa(in, "type"), "dxa") ? 0 : xnum(in, "w", 0) / 20) - (x->hang ? t->side : 0),
                -100, 600);
    }
}

static void blocks(struct dx *x, struct xn *n, const struct pattr *cell, int depth) {
    if (depth > 30) return;
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "p")) read_p(x, k, cell);
        else if (!strcmp(t, "tbl")) {
            if (cell) {
                for (struct xn *r = xk(k, "tr"); r; r = xnext(r))
                    for (struct xn *c = xk(r, "tc"); c; c = xnext(c)) blocks(x, c, cell, depth + 1);
            } else read_tbl(x, k);
        } else if (!strcmp(t, "sdt")) {
            struct xn *c = xk(k, "sdtContent");
            if (c) blocks(x, c, cell, depth + 1);
        } else if (!strcmp(t, "ins") || !strcmp(t, "customXml") || !strcmp(t, "smartTag"))
            blocks(x, k, cell, depth + 1);
        else if (!strcmp(t, "AlternateContent")) {
            struct xn *c = xk(k, "Choice");
            if (c || (c = xk(k, "Fallback"))) blocks(x, c, cell, depth + 1);
        }
    }
}

static void band_fit(
    char *o, int size, const char *s, const u16 *tab) {  // the parts between the tabs become "left|centre|right"
    struct str p[3] = { 0 };
    int at = 0, n = 0;
    for (; *s; s++) {
        if (*s != '|') {
            put(&p[at], s, 1);
            continue;
        }
        while (n < RD_TABS && tab[n] && TAB_HOW(tab[n]) == TS_LEFT) n++;
        int how = n < RD_TABS && tab[n] ? TAB_HOW(tab[n++]) == TS_CENTER ? 1 : 2 : *tab ? 3 : at + 1;
        if (how > at && how < 3) at = how;
        else put(&p[at], " ", 1);
    }
    snprintf(o, size, "%s%s%s%s%s", p[0].b ? p[0].b : "", p[1].b || p[2].b ? "|" : "", p[1].b ? p[1].b : "",
        p[2].b ? "|" : "", p[2].b ? p[2].b : "");
    for (int i = 0; i < 3; i++) free(p[i].b);
}

static void band_text(struct xn *n, struct str *o, int *field, int depth) {  // header or footer as text with {page}
    if (depth > 40) return;
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "t") && *field != 2) xtext(k, o);
        else if (!strcmp(t, "tab")) {
            if (k->up && k->up->name && !strcmp(k->up->name, "r")) put(o, "|", 1);
        } else if (!strcmp(t, "ptab")) {
            const char *al = xa(k, "alignment");
            if (al && *al == 'r' && !(o->b && memchr(o->b, '|', o->n))) put(o, "||", 2);
            else put(o, "|", 1);
        } else if (!strcmp(t, "fldChar")) {
            const char *y = xa(k, "fldCharType");
            *field = y && !strcmp(y, "begin") ? 1 : y && !strcmp(y, "separate") ? *field : 0;
        } else if (!strcmp(t, "instrText") || !strcmp(t, "fldSimple")) {
            struct str s = { 0 };
            if (*t == 'i') xtext(k, &s);
            else put(&s, xa(k, "instr") ? xa(k, "instr") : "", -1);
            const char *w = s.b && strstr(s.b, "NUMPAGES") ? "{pages}"
                : s.b && strstr(s.b, "PAGE")               ? "{page}"
                : s.b && strstr(s.b, "TITLE")              ? "{title}"
                : s.b && strstr(s.b, "DATE")               ? "{date}"
                                                           : NULL;
            free(s.b);
            if (w) {
                put(o, w, -1);
                *field = 2;
            }
            if (*t == 'f') *field = 0;
        } else if (!strcmp(t, "p") && o->n) {
            put(o, " ", 1);
            band_text(k, o, field, depth + 1);
        } else band_text(k, o, field, depth + 1);
    }
}

// the text of a header or footer, "left|centre|right"
static void band_read(struct dx *x, struct xml *h, char out[200]) {
    struct str o = { 0 };
    int field = 0;
    put(&o, "", 0);
    struct xn *jc = deep(h->root, "jc", 0), *par = deep(h->root, "p", 0);
    band_text(h->root, &o, &field, 0);
    const char *al = xa(jc, "val");
    bool bars = strchr(o.b ? o.b : "", '|');
    struct look pl = { x->base, x->pbase, 0 };
    if (par && xa(xk(par, "pPr/pStyle"), "val")) style_look(x, xa(xk(par, "pPr/pStyle"), "val"), &pl, 0);
    if (par) read_ppr(x, xk(par, "pPr"), &pl);
    if (bars && !deep(h->root, "ptab", 0)) band_fit(out, 200, o.b, pl.p.tab);
    else
        snprintf(out, 200, "%s%s",
            bars || !al                                      ? ""
                : !strcmp(al, "center")                      ? "|"
                : !strcmp(al, "right") || !strcmp(al, "end") ? "||"
                                                             : "",
            o.b ? o.b : "");
    free(o.b);
}

static struct xml *band_file(struct dx *x, struct xn *r, char path[300]) {
    const char *tg = r ? rel_target(x->rels, xa(r, "r:id")) : NULL;
    if (!tg) return NULL;
    snprintf(path, 300, "%s%s", *tg == '/' ? "" : "word/", tg + (*tg == '/'));
    return zip_xml(x->z, path);
}

// A paragraph in a frame of its own, mostly the number of the page, stands beside the next one: at its end behind a tab
static void band_frames(struct rdoc *d, struct rband *b) {
    float w = d->pw - d->ml - d->mr;
    for (int i = 0; i < b->np; i++) {
        struct para *p = b->p[i], *q = i + 1 < b->np ? b->p[i + 1] : NULL;
        int how = p->a.page_break - 1;
        if (how < 1) continue;
        p->a.page_break = 0;
        if (q && (q->a.tbl || q->a.page_break > 1 || p->a.tbl)) q = NULL;
        if (how == 1 || !q || !p->n || (q->n && q->a.align != A_LEFT)) {
            if (how > 1) p->a.align = how == 2 ? A_CENTER : A_RIGHT;
            if (!q || q->n || q->a.edge || !p->n) continue;
            rp_free(q);
            memmove(b->p + i + 1, b->p + i + 2, (b->np - i - 2) * sizeof(*b->p));
        } else {
            int tabs = 0;
            for (int k = 0; k < q->n; k++) tabs += q->s[k] == '\t';
            tab_put(q->a.tab, how == 2 ? w / 2 : w, how == 2 ? TS_CENTER : TS_RIGHT, 0);
            q->a.align = A_LEFT;
            if (!tabs || how == 3) rp_add(q, "\t", 1, p->r[0].a);
            for (int r = 0, at = 0; r < p->nr; at += p->r[r++].n) rp_add(q, p->s + at, p->r[r].n, p->r[r].a);
            rp_free(p);
            memmove(b->p + i, b->p + i + 1, (b->np - i - 1) * sizeof(*b->p));
        }
        b->np--;
    }
}

static void band_take(struct dx *x, struct xn *ref, int k) {  // reads a header or footer with everything that is in it
    struct rdoc *d = x->d;
    char path[300];
    struct xml *h = band_file(x, ref, path), *was = x->rels;
    struct xn *top = h ? xk(h->root, k & 1 ? "ftr" : "hdr") : NULL;
    if (top) {
        int from = d->np;
        struct mid m = leave(x);
        x->rels = rels_for(x->z, path);
        x->band = true, x->over = NULL, x->was = NULL;
        blocks(x, top, NULL, 0);
        x->band = false;
        xml_free(x->rels);
        x->rels = was;
        enter(x, m);
        struct rband *b = &d->band[k];
        bool some = false;
        *b = (struct rband){ malloc((d->np - from + 1) * sizeof(*b->p)), d->np - from };
        if (!b->p) abort();
        for (int i = from; i < d->np; i++)
            b->p[i - from] = d->p[i], some |= d->p[i]->n || d->p[i]->a.edge || d->p[i]->a.tbl;
        d->np = from;
        band_frames(d, b);
        if (!some) {
            for (int i = 0; i < b->np; i++) rp_free(b->p[i]);
            free(b->p);
            *b = (struct rband){ 0 };
        }
    }
    xml_free(h);
}

static struct xn *band_ref(struct dx *x, int sec, bool foot, const char *type) {
    struct xn *r = xk(x->sec[sec], foot ? "footerReference" : "headerReference");
    while (r && strcmp(xa(r, "type") ? xa(r, "type") : "default", type)) r = xnext(r);
    return r;
}

// Every section can have a header and a footer of its own, or goes on with those of the one before. A document has one
// of each here, the one that stands over most of the text, and one for the first page.
static void bands(struct dx *x) {
    struct rdoc *d = x->d;
    struct xn *t = xk(x->sec[0], "titlePg");
    struct sum {
        char s[212];
        struct xn *r;
    } *all[2];
    bool titled = t && on(t);
    int best[2] = { 0, 0 };
    for (int f = 0; f < 2; f++) {
        struct sum *v = all[f] = calloc(x->nsec, sizeof(*v));
        long much = -1;
        if (!v) abort();
        for (int i = 0; i < x->nsec; i++) {
            char path[300];
            struct xn *r = band_ref(x, i, f, "default"), *q[1];
            struct xml *h = r ? band_file(x, r, path) : NULL;
            if (h) {
                band_read(x, h, v[i].s);
                if (every(h->root, "drawing", q, 1, 0) || every(h->root, "pict", q, 1, 0)) strcat(v[i].s, "\1");
                v[i].r = r;
                xml_free(h);
            } else if (i) v[i] = v[i - 1];
        }
        for (int i = 0; i < MIN(x->nsec, 3000); i++) {
            long sum = 0;
            for (int k = 0; k < x->nsec; k++) sum += strcmp(v[i].s, v[k].s) ? 0 : x->secn[k];
            if (sum > much) much = sum, best[f] = i;
        }
    }
    bool other = !titled &&
        (strcmp(all[0][0].s, all[0][best[0]].s) || strcmp(all[1][0].s, all[1][best[1]].s));  // in the first section
    d->skip_first = titled || other;
    for (int f = 0; f < 2; f++) {
        struct sum *v = all[f];
        struct xn *one = titled ? band_ref(x, 0, f, "first") : other ? v[0].r : NULL;
        if (x_own(x))
            snprintf(f ? d->foot : d->head, sizeof(d->foot), "%.*s", (int)strcspn(v[best[f]].s, "\1"), v[best[f]].s);
        else {
            if (v[best[f]].r) band_take(x, v[best[f]].r, BD_HEAD + f);
            if (one) band_take(x, one, BD_HEAD1 + f);
        }
    }
    free(all[0]), free(all[1]);
}

int docx_load(struct rdoc *d, struct zipf *z, char *err, int en) {
    struct dx *x = calloc(1, sizeof(*x));
    x->d = d;
    x->z = z;
    struct xml *app = zip_xml(z, "docProps/app.xml");
    struct str by = { 0 };
    if (app) xtext(xk(app->root, "Properties/Application"), &by);
    d->office = !by.b || strcmp(by.b, OWN_APP);
    free(by.b);
    xml_free(app);
    char main_[200] = "word/document.xml";
    struct xml *top = zip_xml(z, "_rels/.rels");
    if (top) {
        for (struct xn *r = xk(top->root, "Relationships/Relationship"); r; r = xnext(r)) {
            const char *t = xa(r, "Type"), *g = xa(r, "Target");
            if (t && g && strstr(t, "/officeDocument")) snprintf(main_, sizeof(main_), "%s", *g == '/' ? g + 1 : g);
        }
        xml_free(top);
    }
    x->doc = zip_xml(z, main_);
    struct xn *body = x->doc ? xk(x->doc->root, "document/body") : NULL;
    if (!body) {
        snprintf(err, en, "This is not a Word document.");
        xml_free(x->doc);
        free(x);
        return -1;
    }
    char rel[220];
    const char *bn = base_name(main_);
    snprintf(rel, sizeof(rel), "%.*s_rels/%s.rels", (int)(bn - main_), main_, bn);
    x->rels = zip_xml(z, rel);
    x->styles = zip_xml(z, "word/styles.xml");
    x->nums = zip_xml(z, "word/numbering.xml");
    x->theme = zip_xml(z, "word/theme/theme1.xml");
    x->base = (struct cattr){ .size = 20, .font = rd_font(d, "Times New Roman") };
    x->pbase = (struct pattr){ .line = 1 };
    struct xml *set = zip_xml(z, "word/settings.xml");
    x->hang = true;
    for (struct xn *q = set ? xk(set->root, "settings/compat/compatSetting") : NULL; q; q = xnext(q))
        if (xa(q, "name") && !strcmp(xa(q, "name"), "compatibilityMode")) x->hang = xnum(q, "val", 12) < 15;
    if (set) d->tabs = clampf(xnum(xk(set->root, "settings/defaultTabStop"), "val", 720) / 20, 4, 400);
    struct xn *adds = set ? xk(set->root, "settings/compat/doNotUseHTMLParagraphAutoSpacing") : NULL;
    d->larger = d->office && !(adds && on(adds));
    xml_free(set);
    if (x->styles) {
        struct xn *df = xk(x->styles->root, "styles/docDefaults");
        read_rpr(x, xk(df, "rPrDefault/rPr"), &x->base);
        struct look l = { x->base, x->pbase, 0 };
        read_ppr(x, xk(df, "pPrDefault/pPr"), &l);
        x->pbase = l.p;
    }
    struct xn *s = NULL;
    if (x->styles)
        for (s = xk(x->styles->root, "styles/style"); s; s = xnext(s)) {
            const char *df = xa(s, "default"), *ty = xa(s, "type");
            if (df && ty && !strcmp(df, "1") && !strcmp(ty, "paragraph")) break;
        }
    if (s) { style_of(x, xa(s, "styleId")); }
    x->def = s;
    struct look n = { x->base, x->pbase, 0 };
    if (s) style_look(x, xa(s, "styleId"), &n, 0);
    d->st[0].c = n.c;
    d->st[0].p = n.p;
    x->map[x->nmap].id = NULL;
    x->map[x->nmap++].to = 0;
    int most = 0;
    for (struct xn *k = body->kid; k; k = k->next)
        most += k->name && (!strcmp(k->name, "p") || !strcmp(k->name, "sdt") || !strcmp(k->name, "sectPr"));
    x->sec = calloc(most + 1, sizeof(*x->sec)), x->secp = calloc(most + 1, sizeof(int)),
    x->secn = calloc(most + 1, sizeof(long));
    for (struct xn *k = body->kid; k; k = k->next) {
        struct xn *q = !k->name          ? NULL
            : !strcmp(k->name, "sectPr") ? k
            : !strcmp(k->name, "p")      ? xk(k, "pPr/sectPr")
            : !strcmp(k->name, "sdt")    ? deep(k, "sectPr", 0)
                                         : NULL;
        if (q) x->sec[x->nsec++] = q;
    }
    blocks(x, body, NULL, 0);
    // the page is that of the section with the most text; headers go on from section to section
    int best = x->nsec - 1;
    long much = -1;
    for (int i = 0, from = 0; i < x->nsec; i++) {
        long sum = 0;
        int to = i == x->nsec - 1 ? d->np : x->secp[i];
        for (int k = from; k < to; k++) sum += d->p[k]->n + 8;
        x->secn[i] = sum;
        if (sum > much) much = sum, best = i;
        from = MAX(from, to);
    }
    notes_put(d, &x->notes);
    x->notes = (struct aside){ .count = x->notes.count };
    struct xn *sec = best >= 0 ? x->sec[best] : NULL;
    if (sec) {
        struct xn *g = xk(sec, "pgSz"), *m = xk(sec, "pgMar");
        d->pw = clampf(xnum(g, "w", 11906) / 20, 100, 3000);
        d->ph = clampf(xnum(g, "h", 16838) / 20, 100, 3000);
        d->ml = clampf(xnum(m, "left", 1440) / 20, 0, d->pw * 0.4f);
        d->mr = clampf(xnum(m, "right", 1440) / 20, 0, d->pw * 0.4f);
        d->mt = clampf(fabs(xnum(m, "top", 1440)) / 20, 0, d->ph * 0.4f);
        d->mb = clampf(fabs(xnum(m, "bottom", 1440)) / 20, 0, d->ph * 0.4f);
        if (xnum(xk(sec, "cols"), "num", 1) > 1) d->lost |= LOST_COLUMNS;
        const char *top = xa(m, "top"), *low = xa(m, "bottom");
        d->hy = clampf(xnum(m, "header", 708) / 20, 0, d->ph * 0.3f),
        d->fy = clampf(xnum(m, "footer", 708) / 20, 0, d->ph * 0.3f);
        d->firm = (top && *top == '-' ? 1 : 0) | (low && *low == '-' ? 2 : 0);
        bands(x);
    }
    free(x->sides.p);
    for (int i = 0; i < 2; i++) {
        xml_free(x->fn[i]);
        xml_free(x->fnr[i]);
    }
    free(x->sec), free(x->secp), free(x->secn);
    struct xml *c = zip_xml(z, "docProps/core.xml");
    if (c) {
        struct xn *k = xk(c->root, "coreProperties");
        struct str o = { 0 };
        put(&o, "", 0);
        xtext(xk(k, "title"), &o);
        snprintf(d->title, sizeof(d->title), "%s", o.b ? o.b : "");
        o.n = 0;
        put(&o, "", 0);
        if (o.b) o.b[0] = 0;
        xtext(xk(k, "creator"), &o);
        snprintf(d->author, sizeof(d->author), "%.*s", (int)o.n, o.b ? o.b : "");
        free(o.b);
        xml_free(c);
    }
    free(x->instr.b);
    xml_free(x->doc);
    xml_free(x->rels);
    xml_free(x->styles);
    xml_free(x->nums);
    free(x->num);
    free(x->lst);
    xml_free(x->theme);
    free(x);
    return 0;
}

// ---- docx, writing ------------------------------------------------------------------------------
#define NS \
    "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\""
#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
static u32 rgb6(color c) { return c == RGB(0x000001) ? 0 : c & 0xFFFFFF; }
#define safe xsafe

// what differs from b, in the order the schema wants
static void write_rpr(struct rdoc *d, struct str *o, struct cattr a, struct cattr b, bool full) {
    struct str p = { 0 };
    if (full || a.font != b.font) {
        struct str f = { 0 };
        safe(&f, d->font[a.font], strlen(d->font[a.font]));
        putf(&p, "<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\"/>", f.b, f.b, f.b);
        free(f.b);
    }
    int x = full ? a.fl : a.fl ^ b.fl;
    if (x & C_BOLD) put(&p, a.fl & C_BOLD ? "<w:b/>" : "<w:b w:val=\"0\"/>", -1);
    if (x & C_ITALIC) put(&p, a.fl & C_ITALIC ? "<w:i/>" : "<w:i w:val=\"0\"/>", -1);
    if (x & C_STRIKE) put(&p, a.fl & C_STRIKE ? "<w:strike/>" : "<w:strike w:val=\"0\"/>", -1);
    if (a.col != b.col || (full && a.col)) {
        if (a.col) putf(&p, "<w:color w:val=\"%06X\"/>", rgb6(a.col));
        else put(&p, "<w:color w:val=\"auto\"/>", -1);
    }
    if (full || a.size != b.size) putf(&p, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", a.size, a.size);
    int hi = -1;
    for (int i = 0; a.hi && i < LEN(MARKERS); i++)
        if (rgb6(a.hi) == (MARKERS[i].c == 1 ? 0 : MARKERS[i].c)) hi = i;
    if (hi >= 0) putf(&p, "<w:highlight w:val=\"%s\"/>", MARKERS[hi].n);
    if (x & C_UNDER) putf(&p, "<w:u w:val=\"%s\"/>", a.fl & C_UNDER ? "single" : "none");
    if (a.hi && hi < 0) putf(&p, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", rgb6(a.hi));
    if (x & (C_SUPER | C_SUB))
        putf(&p, "<w:vertAlign w:val=\"%s\"/>",
            a.fl & C_SUPER     ? "superscript"
                : a.fl & C_SUB ? "subscript"
                               : "baseline");
    if (p.n) putf(o, "<w:rPr>%s</w:rPr>", p.b);
    free(p.b);
}

static void write_keep(struct str *o, const struct pattr *a, const struct pattr *b, bool lone) {
    int x = a->keep ^ b->keep;
    if (!lone && x & KP_NEXT) put(o, a->keep & KP_NEXT ? "<w:keepNext/>" : "<w:keepNext w:val=\"0\"/>", -1);
    if (!lone && x & KP_LINES) put(o, a->keep & KP_LINES ? "<w:keepLines/>" : "<w:keepLines w:val=\"0\"/>", -1);
    if (lone && x & KP_LONE) put(o, a->keep & KP_LONE ? "<w:widowControl w:val=\"0\"/>" : "<w:widowControl/>", -1);
}

static void write_edge(struct str *o, const struct pattr *a, const struct pattr *b) {
    if (a->edge == b->edge && (!a->edge || (a->ecol == b->ecol && a->ewide == b->ewide && a->eroom == b->eroom)))
        return;
    static const char *const E[] = { "top", "left", "bottom", "right" };
    static const u8 B[] = { EDGE_TOP, EDGE_LEFT, EDGE_BOTTOM, EDGE_RIGHT };
    put(o, "<w:pBdr>", -1);
    for (int i = 0; i < 4; i++) {
        if (!(a->edge & B[i])) {
            if (b->edge & B[i]) putf(o, "<w:%s w:val=\"nil\"/>", E[i]);
            continue;
        }
        putf(o, "<w:%s w:val=\"single\" w:sz=\"%d\" w:space=\"%d\" w:color=\"", E[i], MAX(2, a->ewide * 2),
            MIN(a->eroom, 31));
        if (a->ecol) putf(o, "%06X\"/>", rgb6(a->ecol));
        else put(o, "auto\"/>", -1);
    }
    put(o, "</w:pBdr>", -1);
}

static void write_ppr(struct str *o, const struct pattr *a, const struct pattr *b, bool full, bool tight) {
    if (a->shade && !a->tbl && (full || a->shade != b->shade))
        putf(o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", rgb6(a->shade));
    if (memcmp(a->tab, b->tab, sizeof(a->tab))) {
        static const char *const H[] = { "left", "center", "right", "decimal" },
                                 *const L[] = { "none", "dot", "underscore", "hyphen" };
        put(o, "<w:tabs>", -1);
        for (int i = 0; i < RD_TABS && b->tab[i]; i++) {
            bool has = false;
            for (int k = 0; k < RD_TABS; k++) has |= a->tab[k] == b->tab[i];
            if (!has) putf(o, "<w:tab w:val=\"clear\" w:pos=\"%.0f\"/>", TAB_AT(b->tab[i]) * 20);
        }
        for (int i = 0; i < RD_TABS && a->tab[i]; i++)
            putf(o, "<w:tab w:val=\"%s\" w:leader=\"%s\" w:pos=\"%.0f\"/>", H[TAB_HOW(a->tab[i])],
                L[TAB_LEAD(a->tab[i])], TAB_AT(a->tab[i]) * 20);
        put(o, "</w:tabs>", -1);
    }
    if (full || tight || a->before != b->before || a->after != b->after || a->line != b->line || a->fix != b->fix)
        putf(o, "<w:spacing w:before=\"%.0f\" w:after=\"%.0f\" w:line=\"%.0f\" w:lineRule=\"%s\"/>", a->before * 20,
            (tight ? MIN(a->after, 3) : a->after) * 20, a->fix ? fabsf(a->fix) * 20 : (a->line > 0 ? a->line : 1) * 240,
            a->fix > 0       ? "exact"
                : a->fix < 0 ? "atLeast"
                             : "auto");
    if (a->list && a->hang > 0)
        putf(o, "<w:ind w:left=\"%.0f\" w:right=\"%.0f\" w:hanging=\"%.0f\"/>", a->left * 20, a->right * 20,
            a->hang * 20);
    if (!a->list &&
        (full ? a->left || a->right || a->first : a->left != b->left || a->right != b->right || a->first != b->first)) {
        putf(o, "<w:ind w:left=\"%.0f\" w:right=\"%.0f\"", a->left * 20, a->right * 20);
        putf(o, a->first < 0 ? " w:hanging=\"%.0f\"/>" : " w:firstLine=\"%.0f\"/>", fabsf(a->first) * 20);
    }
    if (full ? a->align : a->align != b->align) {
        static const char *const J[] = { "left", "center", "right", "both" };
        putf(o, "<w:jc w:val=\"%s\"/>", J[a->align & 3]);
    }
}

static void style_id(const struct rdoc *d, int i, char *o) {
    if (i < S_FIXED) {
        static const char *const I[] = { "Normal", "Title", "Subtitle", "Heading1", "Heading2", "Heading3", "Heading4",
            "Quote", "Code", "Caption" };
        strcpy(o, I[i]);
    } else {
        (void)d;
        sprintf(o, "Custom%d", i);
    }
}

struct wx {
    int npics;
    u8 *used;
    bool band;  // writes a header or footer, where {page} and so on are fields
};

static const struct {
    const char *n, *f;
} BAND_F[] = { { "{page}", "PAGE" }, { "{pages}", "NUMPAGES" }, { "{title}", "TITLE" }, { "{date}", "DATE" } };

static int band_token(const char *s, int n) {  // which one stands at s, -1: none
    for (int i = 0; n > 5 && *s == '{' && i < LEN(BAND_F); i++) {
        int l = strlen(BAND_F[i].n);
        if (n >= l && !memcmp(s, BAND_F[i].n, l)) return i;
    }
    return -1;
}

static void write_run(
    struct rdoc *d, struct str *o, const struct para *p, int a, int b, struct cattr at, struct wx *w) {
    struct str pr = { 0 };
    struct cattr base = d->st[p->a.style].c;
    write_rpr(d, &pr, at, base, false);
    const char *q = pr.b ? pr.b : "";
    if (at.pic && at.pic <= d->npic) {
        struct rpic *k = &d->pic[at.pic - 1];
        int m = 0;
        while (d->pic[m].data != k->data) m++;
        w->used[m] = 1;
        long cx = k->w * 12700, cy = k->h * 12700;
        int id = ++w->npics;
        struct str al = { 0 };
        if (k->alt) {
            put(&al, " descr=\"", -1);
            xsafe(&al, k->alt, -1);
            put(&al, "\"", 1);
        }
        putf(o,
            "<w:r>%s<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:docPr id=\"%d\" name=\"Picture %d\"%s/><wp:cNvGraphicFramePr/><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"image%d.%s\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rIdP%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>",
            q, cx, cy, id, id, al.b ? al.b : "", id, m, k->ext, m, cx, cy);
        free(al.b);
        free(pr.b);
        return;
    }
    putf(o, "<w:r>%s", q);
    int from = a;
    for (int i = a; i <= b; i++)
        if (i == b || p->s[i] == '\t' || p->s[i] == '\v') {
            if (i > from) {
                put(o, "<w:t xml:space=\"preserve\">", -1);
                safe(o, p->s + from, i - from);
                put(o, "</w:t>", -1);
            }
            if (i < b) put(o, p->s[i] == '\t' ? "<w:tab/>" : "<w:br/>", -1);
            from = i + 1;
        }
    put(o, "</w:r>", -1);
    free(pr.b);
}

static void write_para(struct rdoc *d, struct str *o, int i, int num, struct wx *w) {
    struct para *p = d->p[i];
    const struct pattr *b = &d->st[p->a.style].p;
    char id[32];
    style_id(d, p->a.style, id);
    put(o, "<w:p><w:pPr>", -1);
    if (p->a.style) putf(o, "<w:pStyle w:val=\"%s\"/>", id);
    write_keep(o, &p->a, b, false);
    if (p->a.page_break) put(o, "<w:pageBreakBefore/>", -1);
    write_keep(o, &p->a, b, true);
    if (p->a.list)
        putf(o, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>",
            p->mw > 0 && !p->a.lst ? d->st[p->a.style].outline - 1 : p->a.level, num);
    else if (b->list) put(o, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"0\"/></w:numPr>", -1);
    if (p->a.rule)
        put(o, "<w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"A0A6B2\"/></w:pBdr>", -1);
    else write_edge(o, &p->a, b);
    write_ppr(o, &p->a, b, false, !d->office && p->a.list && i + 1 < d->np && d->p[i + 1]->a.list);
    if (!p->n) write_rpr(d, o, p->r[0].a, d->st[p->a.style].c, false);
    put(o, "</w:pPr>", -1);
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        bool open = a.link && a.link <= d->nlink && (!r || p->r[r - 1].a.link != a.link),
             close = a.link && a.link <= d->nlink && (r + 1 == p->nr || p->r[r + 1].a.link != a.link);
        if (open) putf(o, "<w:hyperlink r:id=\"rIdL%d\">", a.link);
        if (a.pic)
            for (int k = 0; k + 3 <= p->r[r].n; k += 3) write_run(d, o, p, at + k, at + k + 3, a, w);
        else if (w->band) {
            int from = at, end = at + p->r[r].n;
            for (int k = at; k < end;) {
                int f = band_token(p->s + k, end - k);
                if (f < 0) {
                    k++;
                    continue;
                }
                if (k > from) write_run(d, o, p, from, k, a, w);
                putf(o, "<w:fldSimple w:instr=\" %s \">", BAND_F[f].f);
                struct para one = { .s = "1", .n = 1, .a = p->a };
                write_run(d, o, &one, 0, 1, a, w);
                put(o, "</w:fldSimple>", -1);
                from = k += strlen(BAND_F[f].n);
            }
            if (end > from) write_run(d, o, p, from, end, a, w);
        } else if (p->r[r].n) write_run(d, o, p, at, at + p->r[r].n, a, w);
        if (close) put(o, "</w:hyperlink>", -1);
        at += p->r[r].n;
    }
    put(o, "</w:p>", -1);
}

static void write_band(struct str *o, const char *t, bool head, float w) {  // "left|centre|right" with {page} and so on
    putf(o,
        HEAD
        "<w:%s " NS
        "><w:p><w:pPr><w:tabs><w:tab w:val=\"center\" w:pos=\"%.0f\"/><w:tab w:val=\"right\" w:pos=\"%.0f\"/></w:tabs></w:pPr>",
        head ? "hdr" : "ftr", w * 10, w * 20);
    static const struct {
        const char *n, *f;
    } F[] = { { "{page}", "PAGE" }, { "{pages}", "NUMPAGES" }, { "{title}", "TITLE" }, { "{date}", "DATE" } };
    while (*t) {
        if (*t == '|') {
            put(o, "<w:r><w:tab/></w:r>", -1);
            t++;
            continue;
        }
        int i = 0;
        while (i < LEN(F) && strncmp(t, F[i].n, strlen(F[i].n))) i++;
        if (i < LEN(F)) {
            putf(o,
                "<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\"> %s </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r><w:t>1</w:t></w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r>",
                F[i].f);
            t += strlen(F[i].n);
            continue;
        }
        int n = 1;
        while (t[n] && t[n] != '|' && t[n] != '{') n++;
        put(o, "<w:r><w:t xml:space=\"preserve\">", -1);
        safe(o, t, n);
        put(o, "</w:t></w:r>", -1);
        t += n;
    }
    putf(o, "</w:p></w:%s>", head ? "hdr" : "ftr");
}

static void write_nums(const struct rdoc *d, struct str *c, int nums) {
    struct rlist *v = rd_lists(d);
    bool sign[16] = { 0 };
    int *abs = calloc(d->lists + 2, sizeof(int)), n = d->lists + (rd_head_list(d) > d->lists);
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->a.list == LS_BULLET) sign[d->p[i]->a.mark & 15] = true;
    for (int k = 0; k < 19; k++) {
        if (k > 2 && (k - 2 > 15 || !sign[k - 2])) continue;
        putf(c, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", k);
        for (int l = 0; l < 9; l++) {
            struct pattr a = { .list = k == 1 || k == 2 ? LS_CHECK : LS_BULLET,
                .checked = k == 2,
                .level = l,
                .mark = k > 2 ? k - 2 : 0 };
            putf(c,
                "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"%s\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"400\"/></w:pPr></w:lvl>",
                l, list_sign(&a), 400 * (l + 1));
        }
        put(c, "</w:abstractNum>", -1);
    }
    for (int k = 1; k <= n; k++) {
        for (int q = 1; q < k && !abs[k]; q++)
            if (!memcmp(v[q].mark, v[k].mark, 9) && !memcmp(v[q].start + 1, v[k].start + 1, 16) &&
                v[q].head == v[k].head)
                abs[k] = abs[q];
        if (abs[k]) continue;
        abs[k] = nums + k;
        putf(c, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"multilevel\"/>", abs[k]);
        for (int l = 0; l < 9; l++) {
            struct pattr a = { .list = LS_NUMBER, .level = l, .mark = v[k].mark[l] };
            int kind = list_kind(&a, v[k].head), end = list_end(&a, v[k].head);
            putf(c, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/>%s<w:lvlText w:val=\"%s", l,
                v[k].start[l], list_docx(kind), v[k].head ? "<w:suff w:val=\"space\"/>" : "",
                end == NE_BOTH ? "(" : "");
            for (int q = kind == NK_ALL ? 0 : l; q <= l; q++) putf(c, "%%%d%s", q + 1, q < l ? "." : "");
            putf(c, "%s\"/><w:lvlJc w:val=\"left\"/><w:pPr>", end == NE_NONE ? "" : end == NE_DOT ? "." : ")");
            if (v[k].head) put(c, "<w:ind w:left=\"0\" w:firstLine=\"0\"/></w:pPr></w:lvl>", -1);
            else putf(c, "<w:ind w:left=\"%d\" w:hanging=\"400\"/></w:pPr></w:lvl>", 400 * (l + 1));
        }
        put(c, "</w:abstractNum>", -1);
    }
    for (int k = 1; k < 19; k++)
        if (k < 4 || sign[k - 3]) putf(c, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", k, k - 1);
    for (int k = 1; k <= n; k++) {
        putf(c, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/>", nums + k, abs[k]);
        for (int l = 0; l <= v[k].first; l++)
            putf(c, "<w:lvlOverride w:ilvl=\"%d\"><w:startOverride w:val=\"%d\"/></w:lvlOverride>", l, v[k].start[l]);
        put(c, "</w:num>", -1);
    }
    free(abs);
    free(v);
}

// num 1 bullets, 2 empty boxes, 3 ticked boxes, 4.. bullets with other signs, from NUMS one for every numbered list
enum { NUMS = 20 };
#define NUM(I_)                                                                  \
    ({                                                                           \
        const struct pattr *q_ = &d->p[I_]->a;                                   \
        !q_->list                   ? 0                                          \
            : q_->list == LS_NUMBER ? (d->p[I_]->lid ? NUMS + d->p[I_]->lid : 0) \
            : q_->list == LS_CHECK  ? 2 + q_->checked                            \
            : q_->mark & 15         ? 3 + (q_->mark & 15)                        \
                                    : 1;                                         \
    })

static void write_body(struct rdoc *d, struct str *o, struct wx *w) {  // all paragraphs and tables
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i];
        // two tables in a row would become one
        if (i && p->a.tbl && d->p[i - 1]->a.tbl && d->p[i - 1]->a.tbl != p->a.tbl) put(o, "<w:p/>", -1);
        if (!p->a.tbl) {
            int n = NUM(i);
            write_para(d, o, i, n, w);
            i++;
            continue;
        }
        u32 id = p->a.tbl;
        struct rtable *t = rd_table(d, id), none = { .ncol = 1, .w = { 200 } };
        if (!t) t = &none;
        put(o, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>", -1);
        if (t->at) putf(o, "<w:jc w:val=\"%s\"/>", t->at == A_CENTER ? "center" : "right");
        else if (t->left) putf(o, "<w:tblInd w:w=\"%.0f\" w:type=\"dxa\"/>", t->left * 20);
        static const char *const E[] = { "top", "left", "bottom", "right", "insideH", "insideV" };
        put(o, "<w:tblBorders>", -1);
        for (int k = 0; k < 6; k++)
            putf(o, "<w:%s w:val=\"%s\" w:sz=\"4\" w:space=\"0\" w:color=\"%06X\"/>", E[k], t->lines ? "single" : "nil",
                t->grid == RGB(0x000001) ? 0 : (t->grid ? t->grid : 0xB0B5C0) & 0xFFFFFF);
        put(o, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar>", -1);
        putf(o,
            "<w:top w:w=\"%.0f\" w:type=\"dxa\"/><w:left w:w=\"%.0f\" w:type=\"dxa\"/><w:bottom w:w=\"%.0f\" w:type=\"dxa\"/><w:right w:w=\"%.0f\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>",
            t->pad * 20, t->side * 20, t->pad * 20, t->side * 20);
        for (int k = 0; k < t->ncol; k++) putf(o, "<w:gridCol w:w=\"%.0f\"/>", t->w[k] * 20);
        put(o, "</w:tblGrid>", -1);
        while (i < d->np && d->p[i]->a.tbl == id) {
            int row = d->p[i]->a.row, at = 0;
            put(o, "<w:tr>", -1);
            if (d->p[i]->a.head || d->p[i]->a.high) {
                put(o, "<w:trPr>", -1);
                if (d->p[i]->a.high) putf(o, "<w:trHeight w:val=\"%d\" w:hRule=\"atLeast\"/>", d->p[i]->a.high * 10);
                put(o, d->p[i]->a.head ? "<w:tblHeader/></w:trPr>" : "</w:trPr>", -1);
            }
            while (i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == row) {
                struct pattr a = d->p[i]->a;
                for (; at < a.col; at++)
                    put(o, "<w:tc><w:tcPr><w:tcW w:w=\"0\" w:type=\"auto\"/></w:tcPr><w:p/></w:tc>", -1);
                int span = MAX(1, a.span);
                float cw = 0;
                for (int k = a.col; k < a.col + span && k < t->ncol; k++) cw += t->w[k];
                putf(o, "<w:tc><w:tcPr><w:tcW w:w=\"%.0f\" w:type=\"dxa\"/>", cw * 20);
                if (span > 1) putf(o, "<w:gridSpan w:val=\"%d\"/>", span);
                bool below = false;
                for (int k = i + 1; k < d->np && d->p[k]->a.tbl == id && d->p[k]->a.row <= row + 1; k++)
                    if (d->p[k]->a.row == row + 1 && d->p[k]->a.col == a.col && d->p[k]->a.vjoin) below = true;
                if (a.vjoin) put(o, "<w:vMerge/>", -1);
                else if (below) put(o, "<w:vMerge w:val=\"restart\"/>", -1);
                if (a.shade) putf(o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", rgb6(a.shade));
                if (a.va) putf(o, "<w:vAlign w:val=\"%s\"/>", a.va == VC_MIDDLE ? "center" : "bottom");
                put(o, "</w:tcPr>", -1);
                for (; i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == row && d->p[i]->a.col == a.col; i++) {
                    int n = NUM(i);
                    write_para(d, o, i, n, w);
                }
                put(o, "</w:tc>", -1);
                at = a.col + span;
            }
            put(o, "</w:tr>", -1);
        }
        put(o, "</w:tbl>", -1);
    }
    if (d->np && d->p[d->np - 1]->a.tbl && w->band) put(o, "<w:p/>", -1);
}
#undef NUM

static int docx_save(struct rdoc *d, const char *path) {
    struct zipw *z = zip_new();
    struct str o = { 0 }, nums = { 0 }, band[4] = { 0 };
    struct wx w = { .used = calloc(d->npic + 1, 1) };
    if (d->stale) rd_layout(d);
    put(&o, HEAD "<w:document " NS "><w:body>", -1);
    write_body(d, &o, &w);
    if (d->np && d->p[d->np - 1]->a.tbl) put(&o, "<w:p/>", -1);
    static const char *const BN[] = { "header1", "footer1", "header2", "footer2" };
    for (int k = 0; k < 4; k++) {
        if (k > 1 && !d->skip_first) continue;
        const char *plain = k == BD_HEAD ? d->head : k == BD_FOOT ? d->foot : "";
        if (!d->band[k].np && *plain) write_band(&band[k], plain, !(k & 1), d->pw - d->ml - d->mr);
        if (!d->band[k].np) continue;
        struct para **p = d->p;
        int np = d->np;
        d->p = d->band[k].p, d->np = d->band[k].np, w.band = true;
        putf(&band[k], HEAD "<w:%s " NS ">", k & 1 ? "ftr" : "hdr");
        write_body(d, &band[k], &w);
        putf(&band[k], "</w:%s>", k & 1 ? "ftr" : "hdr");
        d->p = p, d->np = np, w.band = false;
    }
    bool land = d->pw > d->ph;
    put(&o, "<w:sectPr>", -1);
    for (int k = 0; k < 4; k++)
        if (band[k].n)
            putf(&o, "<w:%sReference w:type=\"%s\" r:id=\"rIdB%d\"/>", k & 1 ? "footer" : "header",
                k > 1 ? "first" : "default", k);
    putf(&o,
        "<w:pgSz w:w=\"%.0f\" w:h=\"%.0f\"%s/><w:pgMar w:top=\"%.0f\" w:right=\"%.0f\" w:bottom=\"%.0f\" w:left=\"%.0f\" w:header=\"%.0f\" w:footer=\"%.0f\" w:gutter=\"0\"/>",
        d->pw * 20, d->ph * 20, land ? " w:orient=\"landscape\"" : "", d->mt * 20, d->mr * 20, d->mb * 20, d->ml * 20,
        (d->hy > 0 ? d->hy : MAX(d->mt / 2 - 7, 0)) * 20, (d->fy > 0 ? d->fy : MAX(d->mb / 2 - 7, 0)) * 20);
    if (d->skip_first) put(&o, "<w:titlePg/>", -1);
    put(&o, "</w:sectPr></w:body></w:document>", -1);
    struct str c = { 0 };
    put(&c,
        HEAD
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/>",
        -1);
#define PART(N, T)                  \
    "<Override PartName=\"/word/" N \
    ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml." T "+xml\"/>"
    put(&c, PART("document", "document.main") PART("styles", "styles"), -1);
    put(&c, PART("numbering", "numbering") PART("fontTable", "fontTable"), -1);
    put(&c,
        "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>",
        -1);
    for (int k = 0; k < 4; k++)
        if (band[k].n) putf(&c, PART("%s", "%s"), BN[k], k & 1 ? "footer" : "header");
    if (!d->office)
        put(&c,
            "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>",
            -1);
    put(&c, "</Types>", -1);
    zip_put(z, "[Content_Types].xml", c.b, c.n, true);
    c.n = 0;
#define REL(I, T, G)                                                                                           \
    "<Relationship Id=\"" I "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" T \
    "\" Target=\"" G "\"/>"
    put(&c, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    put(&c, REL("rId1", "officeDocument", "word/document.xml"), -1);
    put(&c,
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>",
        -1);
    if (!d->office) put(&c, REL("rId3", "extended-properties", "docProps/app.xml"), -1);
    put(&c, "</Relationships>", -1);
    zip_put(z, "_rels/.rels", c.b, c.n, true);
    c.n = 0;
    if (!d->office) {
        put(&c,
            HEAD
            "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>" OWN_APP
            "</Application></Properties>",
            -1);
        zip_put(z, "docProps/app.xml", c.b, c.n, true);
        c.n = 0;
    }
    zip_put(z, "word/document.xml", o.b, o.n, true);
    put(&c, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    put(&c, REL("rId1", "styles", "styles.xml") REL("rId2", "numbering", "numbering.xml"), -1);
    put(&c, REL("rId3", "fontTable", "fontTable.xml") REL("rId4", "settings", "settings.xml"), -1);
    for (int k = 0; k < 4; k++)
        if (band[k].n) putf(&c, REL("rIdB%d", "%s", "%s.xml"), k, k & 1 ? "footer" : "header", BN[k]);
    size_t own = c.n;
    for (int i = 0; i < d->nlink; i++) {
        putf(&c,
            "<Relationship Id=\"rIdL%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" Target=\"",
            i + 1);
        safe(&c, d->link[i], strlen(d->link[i]));
        put(&c, "\" TargetMode=\"External\"/>", -1);
    }
    for (int i = 0; i < d->npic; i++)
        if (w.used[i]) {
            char n[64];
            snprintf(n, sizeof(n), "word/media/image%d.%s", i, d->pic[i].ext);
            zip_put(z, n, d->pic[i].data, d->pic[i].n, false);
            putf(&c,
                "<Relationship Id=\"rIdP%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"media/image%d.%s\"/>",
                i, i, d->pic[i].ext);
        }
    put(&c, "</Relationships>", -1);
    zip_put(z, "word/_rels/document.xml.rels", c.b, c.n, true);
    for (int k = 0; k < 4; k++) {
        if (!band[k].n) continue;
        char n[64];
        snprintf(n, sizeof(n), "word/%s.xml", BN[k]);
        zip_put(z, n, band[k].b, band[k].n, true);
        free(band[k].b);
        if (!d->band[k].np) continue;
        struct str r = { 0 };  // links and pictures have the same names everywhere
        put(&r, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
        put(&r, c.b + own, c.n - own);
        snprintf(n, sizeof(n), "word/_rels/%s.xml.rels", BN[k]);
        zip_put(z, n, r.b, r.n, true);
        free(r.b);
    }
    c.n = 0;
    put(&c, HEAD "<w:styles " NS "><w:docDefaults><w:rPrDefault>", -1);
    write_rpr(d, &c, d->st[0].c, (struct cattr){ 0 }, true);
    put(&c, "</w:rPrDefault><w:pPrDefault/></w:docDefaults>", -1);
    for (int i = 0; i < d->nst; i++) {
        char id[32], nx[32];
        style_id(d, i, id);
        style_id(d, d->st[i].next, nx);
        putf(&c, "<w:style w:type=\"paragraph\"%s w:styleId=\"%s\"><w:name w:val=\"",
            i ? i >= S_FIXED ? " w:customStyle=\"1\"" : "" : " w:default=\"1\"", id);
        if (i < S_FIXED)
            putf(&c, "%s%s",
                i == S_NORMAL         ? "Normal"
                    : i == S_TITLE    ? "Title"
                    : i == S_SUBTITLE ? "Subtitle"
                    : i == S_QUOTE    ? "Quote"
                    : i == S_CODE     ? "Code"
                                      : FIXED[i],
                "");
        else safe(&c, d->st[i].name, strlen(d->st[i].name));
        put(&c, "\"/>", -1);
        if (i) put(&c, "<w:basedOn w:val=\"Normal\"/>", -1);
        putf(&c, "<w:next w:val=\"%s\"/><w:qFormat/><w:pPr>", nx);
        struct pattr z0 = { 0 }, sk = d->st[i].p;
        if (d->st[i].outline) sk.keep |= KP_NEXT;
        write_keep(&c, &sk, i ? &d->st[0].p : &z0, false);
        write_keep(&c, &sk, i ? &d->st[0].p : &z0, true);
        if (d->st[i].outline && d->st[i].p.list == LS_NUMBER)
            putf(&c, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", d->st[i].outline - 1,
                NUMS + rd_head_list(d));
        write_edge(&c, &d->st[i].p, i ? &d->st[0].p : &z0);
        write_ppr(&c, &d->st[i].p, &d->st[0].p, true, false);
        if (d->st[i].outline) putf(&c, "<w:outlineLvl w:val=\"%d\"/>", d->st[i].outline - 1);
        put(&c, "</w:pPr>", -1);
        struct cattr a = d->st[i].c, b = d->st[0].c;
        struct str r = { 0 };
        write_rpr(d, &r, a, i ? b : (struct cattr){ 0 }, !i);
        if (r.n) put(&c, r.b, r.n);
        free(r.b);
        put(&c, "</w:style>", -1);
    }
    put(&c, "</w:styles>", -1);
    zip_put(z, "word/styles.xml", c.b, c.n, true);
    c.n = 0;
    put(&c, HEAD "<w:numbering " NS ">", -1);
    write_nums(d, &c, NUMS);
    put(&c, "</w:numbering>", -1);
    zip_put(z, "word/numbering.xml", c.b, c.n, true);
    c.n = 0;
    put(&c, HEAD "<w:fonts " NS ">", -1);
    for (int i = 0; i < d->nfont; i++) {
        static const char *const A[] = { "Arial", "Times New Roman", "Courier New" },
                                 *const F[] = { "swiss", "roman", "modern" };
        int f = rd_family(d->font[i]);
        put(&c, "<w:font w:name=\"", -1);
        safe(&c, d->font[i], strlen(d->font[i]));
        putf(&c, "\">%s%s%s<w:family w:val=\"%s\"/><w:pitch w:val=\"%s\"/></w:font>",
            i < 3 ? "<w:altName w:val=\"" : "", i < 3 ? A[f] : "", i < 3 ? "\"/>" : "", F[f],
            f == 2 ? "fixed" : "variable");
    }
    put(&c, "</w:fonts>", -1);
    zip_put(z, "word/fontTable.xml", c.b, c.n, true);
    c.n = 0;
    putf(&c,
        HEAD
        "<w:settings " NS
        "><w:defaultTabStop w:val=\"%.0f\"/><w:compat>%s<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat></w:settings>",
        (d->tabs > 1 ? d->tabs : 36) * 20, d->office && d->larger ? "" : "<w:doNotUseHTMLParagraphAutoSpacing/>");
    zip_put(z, "word/settings.xml", c.b, c.n, true);
    c.n = 0;
    time_t now = time(NULL);
    struct tm m;
    gmtime_r(&now, &m);
    put(&c,
        HEAD
        "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>",
        -1);
    safe(&c, d->title, strlen(d->title));
    put(&c, "</dc:title><dc:creator>", -1);
    safe(&c, d->author, strlen(d->author));
    putf(&c,
        "</dc:creator><dcterms:modified xsi:type=\"dcterms:W3CDTF\">%04d-%02d-%02dT%02d:%02d:%02dZ</dcterms:modified></cp:coreProperties>",
        m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
    zip_put(z, "docProps/core.xml", c.b, c.n, true);
    free(c.b);
    free(o.b);
    free(nums.b);
    free(w.used);
    return zip_write(z, path);
}

// ---- odt, reading -------------------------------------------------------------------------------
struct ox {
    struct rdoc *d;
    struct zipf *z;
    struct xml *con, *sty;
    struct para *cur;
    struct cattr at;
    int list, level, depth, link;
    bool tick, inside;  // inside: places of tabs count from the left indent
    struct xn *lstyle;  // of the list that is being read
    int lst, nlst;      // its number, and how many there were
    bool fresh;         // nothing of it was read yet
    struct {
        const char *id, *style;
        u16 lst;
    } *lists;  // for lists that go on
    int nlists;
    struct aside notes, sides;
};

static struct xn *odt_style(struct ox *x, const char *name, const char *fam) {
    struct xml *f[2] = { x->con, x->sty };
    static const char *const W[] = { "document-content/automatic-styles", "document-styles/styles",
        "document-styles/automatic-styles" };
    for (int i = 0; i < 3 && name; i++) {
        struct xml *q = f[i > 0];
        struct xn *s = q ? xk(q->root, W[i]) : NULL;
        for (s = s ? s->kid : NULL; s; s = s->next)
            if (s->name && !strcmp(s->name, "style")) {
                const char *n = xa(s, "name"), *m = xa(s, "family");
                if (n && m && !strcmp(n, name) && !strcmp(m, fam)) return s;
            }
    }
    return NULL;
}

static void odt_look(struct ox *x, const char *name, const char *fam, struct cattr *a, struct pattr *p, int depth) {
    struct xn *s = odt_style(x, name, fam), *t;
    const char *v;
    if (!s || depth > 12) return;
    odt_look(x, xa(s, "parent-style-name"), fam, a, p, depth + 1);
    if ((t = xk(s, "text-properties"))) {
        if ((v = xa(t, "font-name"))) a->font = rd_font(x->d, v);
        if ((v = xa(t, "font-size")))
            a->size = CLAMP((int)((strchr(v, '%') ? a->size * atof(v) / 200 : len_pt(v, 11)) * 2 + 0.5), 4, 800);
        if ((v = xa(t, "font-weight"))) a->fl = !strcmp(v, "bold") || atoi(v) >= 600 ? a->fl | C_BOLD : a->fl & ~C_BOLD;
        if ((v = xa(t, "font-style"))) a->fl = strcmp(v, "normal") ? a->fl | C_ITALIC : a->fl & ~C_ITALIC;
        if ((v = xa(t, "text-underline-style"))) a->fl = strcmp(v, "none") ? a->fl | C_UNDER : a->fl & ~C_UNDER;
        if ((v = xa(t, "text-line-through-style"))) a->fl = strcmp(v, "none") ? a->fl | C_STRIKE : a->fl & ~C_STRIKE;
        if ((v = xa(t, "color"))) a->col = hex_color(v, 0);
        if ((v = xa(t, "background-color"))) a->hi = hex_color(v, 0);
        if ((v = xa(t, "text-position")))
            a->fl = (a->fl & ~(C_SUPER | C_SUB)) |
                (!strncmp(v, "super", 5) || atoi(v) > 0        ? C_SUPER
                        : !strncmp(v, "sub", 3) || atoi(v) < 0 ? C_SUB
                                                               : 0);
        if (a->col == RGB(0x000001)) a->col = 0;
    }
    if (p && (t = xk(s, "paragraph-properties"))) {
        if ((v = xa(t, "text-align")))
            p->align = !strcmp(v, "center")                ? A_CENTER
                : !strcmp(v, "end") || !strcmp(v, "right") ? A_RIGHT
                : !strcmp(v, "justify")                    ? A_JUSTIFY
                                                           : 0;
        p->left = clampf(len_pt(xa(t, "margin-left"), p->left), 0, 400);
        p->right = clampf(len_pt(xa(t, "margin-right"), p->right), 0, 400);
        p->first = clampf(len_pt(xa(t, "text-indent"), p->first), -p->left, 300);
        p->before = clampf(len_pt(xa(t, "margin-top"), p->before), 0, 200);
        p->after = clampf(len_pt(xa(t, "margin-bottom"), p->after), 0, 200);
        if ((v = xa(t, "line-height")) && strchr(v, '%')) p->line = clampf(atof(v) / 100, 0.6f, 5), p->fix = 0;
        else if (v && len_pt(v, 0) > 1) p->fix = MIN(len_pt(v, 0), 400);
        if ((v = xa(t, "line-height-at-least")) && len_pt(v, 0) > 1) p->fix = -MIN(len_pt(v, 0), 400);
        if ((v = xa(t, "keep-with-next"))) p->keep = (p->keep & ~KP_NEXT) | (strcmp(v, "always") ? 0 : KP_NEXT);
        if ((v = xa(t, "keep-together"))) p->keep = (p->keep & ~KP_LINES) | (strcmp(v, "always") ? 0 : KP_LINES);
        if ((v = xa(t, "widows")) || (v = xa(t, "orphans")))
            p->keep = (p->keep & ~KP_LONE) | (atoi(v) > 1 ? 0 : KP_LONE);
        static const char *const BO[] = { "border", "border-top", "border-bottom", "border-left", "border-right" };
        for (int k = 0; k < 5; k++) {
            if (!(v = xa(t, BO[k]))) continue;
            int bits = k ? 1 << (k - 1) : EDGE_ALL;
            const char *h = strchr(v, '#'), *room = xa(t, k ? sfmt("padding%s", BO[k] + 6) : "padding");
            p->edge &= ~bits;
            if (!strcmp(v, "none") || strstr(v, "hidden")) continue;
            p->edge |= bits;
            p->ewide = CLAMP((int)(len_pt(v, 0.75f) * 4 + 0.5f), 1, 60);
            p->ecol = h ? hex_color(h, 0) : 0;
            if (!room) room = xa(t, "padding");
            if (room) p->eroom = CLAMP((int)(len_pt(room, 1) + 0.5f), 0, 31);
        }
        if ((v = xa(t, "break-before")) && !strcmp(v, "page")) p->page_break = 1;
        if ((v = xa(t, "background-color"))) p->shade = hex_color(v, 0);
        if (xk(t, "tab-stops")) {
            memset(p->tab, 0, sizeof(p->tab));
            for (struct xn *q = xk(t, "tab-stops/tab-stop"); q; q = xnext(q)) {
                const char *le = xa(q, "leader-style"), *lt = xa(q, "leader-text");
                v = xa(q, "type") ? xa(q, "type") : "left";
                float to = len_pt(xa(q, "position"), 0) + (x->inside ? p->left : 0);
                int lead = !le || !strcmp(le, "none")             ? TL_NONE
                    : !strcmp(le, "dotted") || (lt && *lt == '.') ? TL_DOTS
                    : lt && *lt == '-'                            ? TL_DASHES
                                                                  : TL_LINE;
                if (to > 0 && to < 2000)
                    tab_put(p->tab, to,
                        !strcmp(v, "center")      ? TS_CENTER
                            : !strcmp(v, "right") ? TS_RIGHT
                            : !strcmp(v, "char")  ? TS_POINT
                                                  : TS_LEFT,
                        lead);
            }
        }
    }
}

static void odt_blocks(struct ox *x, struct xn *n, const struct pattr *cell, int depth);

static void odt_aside(
    struct ox *x, struct xn *n, struct aside *to, const char *no) {  // a note or a box in the middle of a paragraph
    struct para *cur = x->cur;
    int link = x->link, level = x->level, lst = x->lst, from = x->d->np;
    struct xn *ls = x->lstyle;
    x->link = x->level = 0;
    x->lstyle = NULL;
    odt_blocks(x, n, NULL, x->depth + 5);
    if (no && x->d->np > from) note_mark(x->d->p[from], no);
    aside_take(x->d, to, from);
    x->cur = cur;
    x->link = link;
    x->level = level;
    x->lst = lst;
    x->lstyle = ls;
}

static bool odt_chart(struct ox *x, const struct xn *k, struct cattr a) {  // as a picture
    struct book *b = bk_new();
    struct chart *c = odf_chart(b, x->z, k);
    int g = 0;
    if (c) {
        float w = c->w, h = c->h;
        size_t m;
        u8 *png = chart_png(b, c, w, h, &m);
        if (png) g = rd_pic(x->d, png, m, "png", w, h);
        free(png);
        chart_drop(c);
    }
    bk_free(b);
    if (!g) return false;
    a.pic = g;
    a.link = 0;
    rp_add(x->cur, "\xEF\xBF\xBC", 3, a);
    x->d->lost |= LOST_SHAPES;
    return true;
}

static void odt_runs(struct ox *x, struct xn *n, struct cattr a) {
    if (++x->depth > 60) {
        x->depth--;
        return;
    }
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        a.link = x->link;
        a.pic = 0;
        if (!t) {
            struct str s = { 0 };
            bool sp = x->cur->n && x->cur->s[x->cur->n - 1] == ' ';
            for (const char *c = k->text; *c; c++) {
                bool w = *c == ' ' || *c == '\n' || *c == '\t' || *c == '\r';
                if (w && sp) continue;
                put(&s, w ? " " : c, 1);
                sp = w;
            }
            if (s.n) rp_add(x->cur, s.b, s.n, a);
            free(s.b);
        } else if (!strcmp(t, "span")) {
            struct cattr b = a;
            odt_look(x, xa(k, "style-name"), "text", &b, NULL, 0);
            odt_runs(x, k, b);
        } else if (!strcmp(t, "s")) {
            for (int i = MIN(200, (int)xnum(k, "c", 1)); i > 0; i--) rp_add(x->cur, " ", 1, a);
        } else if (!strcmp(t, "tab")) rp_add(x->cur, "\t", 1, a);
        else if (!strcmp(t, "line-break")) rp_add(x->cur, "\v", 1, a);
        else if (!strcmp(t, "a")) {
            int was = x->link;
            x->link = rd_link(x->d, xa(k, "href"));
            struct cattr b = a;
            b.col = RGB(0x1A5FD0);
            b.fl |= C_UNDER;
            odt_runs(x, k, b);
            x->link = was;
        } else if (!strcmp(t, "note")) {
            struct str no = { 0 };
            xtext(xk(k, "note-citation"), &no);
            if (!no.n) putf(&no, "%d", ++x->notes.count);
            struct cattr b = a;
            b.fl |= C_SUPER;
            rp_add(x->cur, no.b, no.n, b);
            if (xk(k, "note-body")) odt_aside(x, xk(k, "note-body"), &x->notes, no.b);
            free(no.b);
        } else if (!strcmp(t, "annotation")) x->d->lost |= LOST_COMMENTS;
        else if (!strcmp(t, "frame") && xk(k, "text-box")) odt_aside(x, xk(k, "text-box"), &x->sides, NULL);
        else if (!strcmp(t, "custom-shape") || !strcmp(t, "rect") || !strcmp(t, "ellipse") || !strcmp(t, "caption") ||
            !strcmp(t, "polygon") || !strcmp(t, "line") || !strcmp(t, "path")) {
            if (xk(k, "p")) odt_aside(x, k, &x->sides, NULL);
            x->d->lost |= LOST_SHAPES;
        } else if (!strcmp(t, "frame") && xk(k, "object") && odt_chart(x, k, a)) {
        } else if (!strcmp(t, "frame")) {
            const char *h = xa(xk(k, "image"), "href");
            size_t m;
            char *b = h ? zip_get(x->z, h, &m) : NULL;
            int p = b ? rd_pic(x->d, b, m, file_ext(h), len_pt(xa(k, "width"), 0), len_pt(xa(k, "height"), 0)) : 0;
            free(b);
            if (p) {
                struct xn *de = xk(k, "desc") ? xk(k, "desc") : xk(k, "title");
                struct str al = { 0 };
                if (de) xtext(de, &al);
                if (al.n) x->d->pic[p - 1].alt = al.b;
                else free(al.b);
                struct cattr q = a;
                q.pic = p;
                q.link = 0;
                rp_add(x->cur, "\xEF\xBF\xBC", 3, q);
            } else x->d->lost |= LOST_SHAPES;
        } else if (!strcmp(t, "soft-page-break") || !strncmp(t, "bookmark", 8)) {
        } else odt_runs(x, k, a);
    }
    x->depth--;
}

static struct xn *odt_list_level(struct xn *style, int lv) {
    struct xn *l = style ? style->kid : NULL;
    for (; l; l = l->next)
        if (l->name && !strncmp(l->name, "list-level-style-", 17) && (int)xnum(l, "level", 0) == lv + 1) return l;
    return NULL;
}

static u8 odt_mark(const struct xn *l, int lv, bool head) {  // of a level with numbers
    const char *f = xa(l, "num-format"), *b = xa(l, "num-prefix"), *e = xa(l, "num-suffix");
    int kind = xnum(l, "display-levels", 1) > 1 ? NK_ALL : list_letter_kind(f);
    return list_mark(kind,
        e && strchr(e, ')')       ? b && strchr(b, '(') ? NE_BOTH : NE_PAREN
            : e && strchr(e, '.') ? NE_DOT
                                  : NE_NONE,
        lv, head);
}

static void odt_level(struct ox *x, struct para *p, int start) {  // list, sign and number of an entry
    int lv = p->a.level;
    struct xn *l = odt_list_level(x->lstyle, lv);
    p->a.list = LS_BULLET;
    if (!l) return;
    if (!strcmp(l->name, "list-level-style-number")) {
        const char *f = xa(l, "num-format");
        if (!f || !*f) {  // without anything in front
            p->a.list = 0;
            p->a.left = RD_STEP * (lv + 1);
            return;
        }
        p->a.list = LS_NUMBER;
        p->a.lst = x->lst;
        p->a.mark = odt_mark(l, lv, false);
        p->a.start = start ? start : x->fresh ? CLAMP((int)xnum(l, "start-value", 0), 0, 60000) : 0;
        x->fresh = false;
        return;
    }
    int m = list_sign_of(xa(l, "bullet-char"), lv);
    if (m < 0) p->a.list = LS_CHECK, p->a.checked = m == -2;
    else p->a.mark = m;
}

static void odt_heading(
    struct ox *x, struct para *p, int lv, const char *start) {  // the numbers of headings are a style of their own
    static const u16 HEADS = 60001;
    struct xn *l = x->sty ? xk(x->sty->root, "document-styles/styles/outline-style") : NULL;
    for (l = l ? l->kid : NULL; l; l = l->next)
        if (l->name && !strcmp(l->name, "outline-level-style") && (int)xnum(l, "level", 0) == lv) break;
    const char *f = xa(l, "num-format");
    if (!f || !*f) return;
    p->a.list = LS_NUMBER;
    p->a.level = MIN(lv - 1, 8);
    p->a.lst = HEADS;
    p->a.mark = odt_mark(l, p->a.level, true);
    p->a.left = p->a.first = 0;
    p->a.start = start ? CLAMP(atoi(start), 1, 60000) : 0;
    struct pattr *q = &x->d->st[p->a.style].p;  // new headings get one too
    q->list = LS_NUMBER, q->level = p->a.level, q->lst = HEADS, q->mark = p->a.mark;
}

static void odt_blocks(struct ox *x, struct xn *n, const struct pattr *cell, int depth) {
    if (depth > 40) return;
    bool first = true, head = n->name && !strcmp(n->name, "list-header");
    int start = n->name && !strcmp(n->name, "list-item") ? CLAMP((int)xnum(n, "start-value", 0), 0, 60000) : 0;
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "p") || !strcmp(t, "h")) {
            int s = 0;
            const char *sn = xa(k, "style-name");
            if (*t == 'h') s = S_H1 + CLAMP((int)xnum(k, "outline-level", 1), 1, 4) - 1;
            else {
                struct xn *q = odt_style(x, sn, "paragraph");
                const char *par = q ? xa(q, "parent-style-name") : NULL;
                for (int i = 0; i < 2; i++) {
                    const char *v = i ? par : sn;
                    if (v && !strcmp(v, "Title")) s = S_TITLE;
                    if (v && !strcmp(v, "Subtitle")) s = S_SUBTITLE;
                    if (v && (!strcmp(v, "Quotations") || !strcmp(v, "Quote"))) s = S_QUOTE;
                    if (v && (!strcmp(v, "Preformatted_20_Text") || !strcmp(v, "Code"))) s = S_CODE;
                    if (v && !strcmp(v, "Caption")) s = S_CAPTION;
                }
            }
            struct para *p = rp_new(x->d, s);
            struct cattr a = s ? p->r[0].a : x->d->st[0].c;
            struct pattr pa = p->a;
            odt_look(x, sn, "paragraph", &a, &pa, 0);
            pa.style = s;
            p->a = pa;
            const char *label = xa(k, "is-list-header");
            if (*t == 'h' && !cell && !(label && !strcmp(label, "true")))
                odt_heading(x, p, MAX(1, (int)xnum(k, "outline-level", 1)), xa(k, "start-value"));
            if (x->level) {
                int lv = MIN(8, x->level - 1);
                p->a.list = p->a.start = p->a.mark = p->a.lst = 0;
                p->a.first = 0;
                if (!first || head) p->a.left = RD_STEP * (lv + 1);  // goes on below the entry
                else if (!x->d->st[s].outline || cell) {
                    p->a.level = lv;
                    p->a.left = 0;
                    odt_level(x, p, start);
                } else {  // a heading in a list, as other programs number them
                    p->a.level = lv;
                    p->a.left = 0;
                    odt_level(x, p, start);
                    if (p->a.list != LS_NUMBER) p->a.list = 0;
                }
                first = false;
            }
            if (cell) {
                rp_cell(p, cell);
                p->a.page_break = 0;
            }
            p->r[0].a = a;
            x->cur = p;
            int side = x->sides.n;
            odt_runs(x, k, a);
            if (x->sides.n > side && !p->n && !cell) rp_free(p);  // nothing but the box
            else rd_push(x->d, p);
            for (int i = side; i < x->sides.n && cell; i++) rp_cell(x->sides.p[i], cell);
            aside_put(x->d, &x->sides, side);
        } else if (!strcmp(t, "list")) {
            struct xn *was = x->lstyle;
            int lst = x->lst;
            const char *sn = xa(k, "style-name"), *id = xa(k, "id"), *on = xa(k, "continue-list"),
                       *cn = xa(k, "continue-numbering");
            if (sn) {
                x->lstyle = NULL;
                struct xml *f[2] = { x->con, x->sty };
                for (int i = 0; i < 2 && !x->lstyle; i++)
                    if (f[i]) {
                        struct xn *s =
                            xk(f[i]->root, i ? "document-styles/styles" : "document-content/automatic-styles");
                        for (s = s ? s->kid : NULL; s; s = s->next)
                            if (s->name && !strcmp(s->name, "list-style") && xa(s, "name") &&
                                !strcmp(xa(s, "name"), sn))
                                x->lstyle = s;
                    }
            }
            x->fresh = !on && !(cn && !strcmp(cn, "true"));
            if (!x->level) {
                x->lst = 0;
                for (int i = x->nlists - 1; i >= 0 && !x->lst; i--)
                    if (on ? x->lists[i].id && !strcmp(x->lists[i].id, on)
                           : cn && !strcmp(cn, "true") && (!sn || !x->lists[i].style || !strcmp(x->lists[i].style, sn)))
                        x->lst = x->lists[i].lst;
                if (!x->lst) x->lst = MIN(++x->nlst, 60000);
                if (!(x->nlists & 15)) x->lists = realloc(x->lists, (x->nlists + 16) * sizeof(*x->lists));
                x->lists[x->nlists].id = id;
                x->lists[x->nlists].style = sn;
                x->lists[x->nlists++].lst = x->lst;
            }
            x->level++;
            for (struct xn *i = k->kid; i; i = i->next)
                if (i->name && (!strcmp(i->name, "list-item") || !strcmp(i->name, "list-header")))
                    odt_blocks(x, i, cell, depth + 1);
            x->level--;
            x->lst = lst;
            x->lstyle = was;
        } else if (!strcmp(t, "table") && !cell) {
            struct rtable *tb = rd_table(x->d, 0);
            u32 id = tb->id;
            int cols = 0, row = 0;
            for (struct xn *c = xk(k, "table-column"); c; c = xnext(c)) {
                struct xn *q = odt_style(x, xa(c, "style-name"), "table-column");
                float w = len_pt(xa(xk(q, "table-column-properties"), "column-width"), 90);
                for (int i = MIN(32, (int)xnum(c, "number-columns-repeated", 1)); i > 0 && cols < 32; i--)
                    tb->w[cols++] = clampf(w, 3, 1500);
            }
            tb->ncol = MAX(1, cols);
            if (!cols) tb->w[0] = 100;
            struct xn *tp = xk(odt_style(x, xa(k, "style-name"), "table"), "table-properties");
            const char *al = xa(tp, "align");
            tb->at = !al ? A_LEFT : !strcmp(al, "center") ? A_CENTER : !strcmp(al, "right") ? A_RIGHT : A_LEFT;
            if (!tb->at) tb->left = clampf(len_pt(xa(tp, "margin-left"), 0), -100, 600);
            tb->lines = false;
            tb->pad = 0;
            struct {
                int rows, to, span;
                color shade;
            } under[32] = { 0 };
            for (int pass = 0; pass < 2; pass++)
                for (struct xn *r = pass ? xk(k, "table-row") : xk(k, "table-header-rows/table-row"); r && row < 5000;
                    r = xnext(r), row++) {
                    int col = 0;
                    struct xn *rp = xk(odt_style(x, xa(r, "style-name"), "table-row"), "table-row-properties");
                    int high =
                        (int)clampf(len_pt(xa(rp, "min-row-height"), len_pt(xa(rp, "row-height"), 0)) * 2, 0, 6000);
                    for (struct xn *c = r->kid; c && col < tb->ncol; c = c->next) {
                        if (!c->name || (strcmp(c->name, "table-cell") && strcmp(c->name, "covered-table-cell")))
                            continue;
                        if (*c->name == 'c') {  // below a cell that is joined downwards, else to the right of one
                            for (int i = CLAMP((int)xnum(c, "number-columns-repeated", 1), 1, 32);
                                i > 0 && col < tb->ncol; i--, col++)
                                if (under[col].rows > 0 && under[col].to > row) {
                                    struct para *p = rp_new(x->d, 0);
                                    p->a.tbl = id;
                                    p->a.row = row;
                                    p->a.col = col;
                                    p->a.span = under[col].span;
                                    p->a.vjoin = 1;
                                    p->a.shade = under[col].shade;
                                    p->a.high = high;
                                    p->a.after = 0;
                                    rd_push(x->d, p);
                                }
                            continue;
                        }
                        struct pattr a = { .tbl = id,
                            .row = row,
                            .col = col,
                            .span = CLAMP((int)xnum(c, "number-columns-spanned", 1), 1, 32 - col),
                            .high = high,
                            .head = !pass };
                        struct xn *q = odt_style(x, xa(c, "style-name"), "table-cell");
                        struct xn *cp = xk(q, "table-cell-properties");
                        const char *va = xa(cp, "vertical-align");
                        a.va = !va                  ? VC_TOP
                            : !strcmp(va, "middle") ? VC_MIDDLE
                            : !strcmp(va, "bottom") ? VC_BOTTOM
                                                    : VC_TOP;
                        a.shade = hex_color(xa(cp, "background-color"), 0);
                        static const char *const B[] = { "border", "border-left", "border-top", "border-bottom",
                            "border-right" };
                        tb = rd_table(x->d, id);
                        for (int i = 0; i < 5; i++) {
                            const char *v = xa(cp, B[i]), *c = v ? strchr(v, '#') : NULL;
                            if (!v || !strcmp(v, "none")) continue;
                            tb->lines = true;
                            if (c) tb->grid = hex_color(c + 1, 0);
                            if (tb->grid == RGB(0xB0B5C0)) tb->grid = 0;
                        }
                        tb->pad =
                            MAX(tb->pad, clampf(len_pt(xa(cp, "padding"), len_pt(xa(cp, "padding-top"), 0)), 0, 40));
                        tb->side = clampf(len_pt(xa(cp, "padding"), len_pt(xa(cp, "padding-left"), tb->side)), 0, 60);
                        int was = x->d->np, lv = x->level, lst = x->lst;
                        struct xn *ls = x->lstyle;
                        x->level = 0;
                        odt_blocks(x, c, &a, depth + 1);
                        x->level = lv, x->lst = lst, x->lstyle = ls;
                        if (x->d->np == was) {
                            struct para *p = rp_new(x->d, 0);
                            struct pattr b = p->a;
                            b.tbl = id;
                            b.row = row;
                            b.col = col;
                            b.span = a.span;
                            p->a = b;
                            rd_push(x->d, p);
                        }
                        int down = CLAMP((int)xnum(c, "number-rows-spanned", 1), 1, 5000);
                        if (down > 1 && col < 32) {
                            under[col].rows = down;
                            under[col].to = row + down;
                            under[col].span = a.span;
                            under[col].shade = a.shade;
                        }
                        int over = 0;  // the covered cells to the right, which some programs leave out
                        for (struct xn *e = c->next; e && over < a.span - 1; e = e->next)
                            if (e->name) {
                                if (strcmp(e->name, "covered-table-cell")) break;
                                over += CLAMP((int)xnum(e, "number-columns-repeated", 1), 1, 32);
                            }
                        col += MAX(1, a.span - over);
                    }
                    tb = rd_table(x->d, id);
                }
        } else if (!strcmp(t, "section") || !strcmp(t, "text-box") || !strcmp(t, "table") || !strcmp(t, "table-row") ||
            !strcmp(t, "table-cell") || !strcmp(t, "index-body") || !strcmp(t, "table-of-content"))
            odt_blocks(x, k, cell, depth + 1);
        else if (!strcmp(t, "tracked-changes")) x->d->lost |= LOST_CHANGES;
    }
}

static void odt_band(struct xn *n, struct str *o, int depth) {  // header or footer as text with {page}
    if (depth < 30)
        for (struct xn *k = n->kid; k; k = k->next) {
            const char *t = k->name;
            if (!t) put(o, k->text, -1);
            else if (!strcmp(t, "tab")) put(o, "|", 1);
            else if (!strcmp(t, "s")) put(o, " ", 1);
            else if (!strcmp(t, "page-number")) put(o, "{page}", 6);
            else if (!strcmp(t, "page-count")) put(o, "{pages}", 7);
            else if (!strcmp(t, "title")) put(o, "{title}", 7);
            else if (!strcmp(t, "date")) put(o, "{date}", 6);
            else {
                if (!strcmp(t, "p") && o->n) put(o, " ", 1);
                odt_band(k, o, depth + 1);
            }
        }
}

static int odt_load(struct rdoc *d, struct zipf *z, char *err, int en) {
    struct ox x = { .d = d, .z = z };
    x.con = zip_xml(z, "content.xml");
    x.sty = zip_xml(z, "styles.xml");
    struct xn *b = x.con ? xk(x.con->root, "document-content/body/text") : NULL;
    if (!b) {
        snprintf(err, en, "This is not a text document.");
        xml_free(x.con);
        xml_free(x.sty);
        return -1;
    }
    struct xml *set = zip_xml(z, "settings.xml");
    x.inside = true;
    for (struct xn *q = set ? xk(set->root, "document-settings/settings/config-item-set") : NULL; q; q = xnext(q))
        for (struct xn *i = xk(q, "config-item"); i; i = xnext(i))
            if (xa(i, "name") && !strcmp(xa(i, "name"), "TabsRelativeToIndent")) {
                struct str v = { 0 };
                xtext(i, &v);
                x.inside = !(v.b && strstr(v.b, "false"));
                free(v.b);
            } else if (xa(i, "name") && !strcmp(xa(i, "name"), "AddParaTableSpacing")) {
                struct str v = { 0 };
                xtext(i, &v);
                d->office = true, d->larger = v.b && strstr(v.b, "false");
                free(v.b);
            }
    xml_free(set);
    if (x.sty) {
        struct xn *s = xk(x.sty->root, "document-styles/styles/default-style");
        while (s && strcmp(xa(s, "family") ? xa(s, "family") : "", "paragraph")) s = xnext(s);
        struct xn *t = xk(s, "text-properties");
        const char *v = xa(xk(s, "paragraph-properties"), "tab-stop-distance");
        if (v) d->tabs = clampf(len_pt(v, 36), 4, 400);
        if ((v = xa(t, "font-name"))) d->st[0].c.font = rd_font(d, v);
        if ((v = xa(t, "font-size"))) d->st[0].c.size = CLAMP((int)(len_pt(v, 11) * 2 + 0.5), 4, 800);
        d->st[0].p = (struct pattr){ .line = 1.1f };
        odt_look(&x, "Standard", "paragraph", &d->st[0].c, &d->st[0].p, 0);
        for (int i = 1; i < 5; i++) {
            char n[32];
            snprintf(n, sizeof(n), "Heading_20_%d", i);
            if (odt_style(&x, n, "paragraph")) {
                struct cattr a = d->st[0].c;
                struct pattr p = d->st[0].p;
                odt_look(&x, n, "paragraph", &a, &p, 0);
                d->st[S_H1 + i - 1].c = a;
                d->st[S_H1 + i - 1].p = p;
            }
        }
        struct xn *g = xk(x.sty->root, "document-styles/automatic-styles/page-layout/page-layout-properties");
        if (g) {
            d->pw = clampf(len_pt(xa(g, "page-width"), d->pw), 100, 3000);
            d->ph = clampf(len_pt(xa(g, "page-height"), d->ph), 100, 3000);
            d->ml = clampf(len_pt(xa(g, "margin-left"), d->ml), 0, d->pw * .4f);
            d->mr = clampf(len_pt(xa(g, "margin-right"), d->mr), 0, d->pw * .4f);
            d->mt = clampf(len_pt(xa(g, "margin-top"), d->mt), 0, d->ph * .4f);
            d->mb = clampf(len_pt(xa(g, "margin-bottom"), d->mb), 0, d->ph * .4f);
        }
        struct xn *pl = xk(x.sty->root, "document-styles/automatic-styles/page-layout"),
                  *mp = xk(x.sty->root, "document-styles/master-styles/master-page");
        for (int f = 0; f < 2; f++) {
            struct xn *h = xk(mp, f ? "footer" : "header");
            if (!h) continue;
            struct str o = { 0 };
            put(&o, "", 0);
            odt_band(h, &o, 0);
            snprintf(f ? d->foot : d->head, sizeof(d->head), "%s", o.b);
            free(o.b);
            float more =
                len_pt(xa(xk(pl, f ? "footer-style/header-footer-properties" : "header-style/header-footer-properties"),
                           "min-height"),
                    28);
            *(f ? &d->mb : &d->mt) += clampf(more, 0, 150);
        }
    }
    odt_blocks(&x, b, NULL, 0);
    notes_put(d, &x.notes);
    free(x.sides.p);
    free(x.lists);
    xml_free(x.con);
    xml_free(x.sty);
    return 0;
}

// ---- html and Markdown, reading -----------------------------------------------------------------
struct hx {
    struct rdoc *d;
    struct para *cur;
    int list, level;
    bool check, checked, space, item;  // item: the sign of the entry was not used yet
    int lst, nlst, start;
    u8 mark[10];
    struct pattr cell;
    int depth;
};

static void h_end(struct hx *x) {
    if (x->cur) {
        struct para *q = x->cur;
        if (q->a.list && q->n >= 4 && (!memcmp(q->s, "☐ ", 4) || !memcmp(q->s, "☑ ", 4))) {
            q->a.checked = q->s[2] == "☑"[2];
            q->a.list = LS_CHECK;
            q->a.mark = 0;
            rp_cut(q, 0, 4);
        }
        while (q->n && q->s[q->n - 1] == ' ' && q->a.style != S_CODE) rp_cut(q, q->n - 1, q->n);
        rd_push(x->d, x->cur);
        x->cur = NULL;
    }
    x->space = true;
}

static struct para *h_para(struct hx *x, int style) {
    if (!x->cur) {
        struct para *p = rp_new(x->d, style);
        if (x->level && x->item) {
            p->a.list = x->check ? LS_CHECK : x->list;
            p->a.checked = x->checked;
            p->a.level = MIN(8, x->level - 1);
            p->a.mark = x->check ? 0 : x->mark[p->a.level];
            if (p->a.list == LS_NUMBER) {
                p->a.lst = x->lst;
                p->a.start = x->start;
                x->start = 0;
            }
            x->item = false;
        } else if (x->level) p->a.left = RD_STEP * MIN(9, x->level);
        if (x->cell.tbl) {
            rp_cell(p, &x->cell);
            p->a.after = 0;
        }
        x->cur = p;
        x->space = true;
    }
    return x->cur;
}

static const char *doc_dir;   // folder of the page that is being opened, for its pictures; NULL for pasted text
static struct zipf *doc_zip;  // an e-book: the pictures are in there
static bool doc_md;           // Markdown: links of pictures that are not there have to survive

static u8 *un64(const char *c, size_t *n) {
    u8 *o = malloc(strlen(c) + 4);
    u32 v = 0;
    int q = 0;
    *n = 0;
    for (; *c; c++) {
        int e = *c >= 'A' && *c <= 'Z' ? *c - 'A'
            : *c >= 'a' && *c <= 'z'   ? *c - 71
            : *c >= '0' && *c <= '9'   ? *c + 4
            : *c == '+'                ? 62
            : *c == '/'                ? 63
                                       : -1;
        if (e < 0) continue;
        v = v << 6 | e;
        if (++q == 4) {
            o[(*n)++] = v >> 16;
            o[(*n)++] = v >> 8;
            o[(*n)++] = v;
            q = 0;
        }
    }
    if (q == 3) {
        o[(*n)++] = v >> 10;
        o[(*n)++] = v >> 2;
    } else if (q == 2) o[(*n)++] = v >> 4;
    return o;
}

// The picture of an <img>: inside of the page, or a file next to it. Pictures of the internet are not fetched, their
// owner would learn when the document is opened.
static int h_pic(struct rdoc *d, struct node *k) {
    const char *u = attr(k, "src"), *c;
    int pic = 0;
    size_t n;
    if (!u) u = attr(k, "xlink:href");
    if (!u) u = attr(k, "href");
    if (!u) return 0;
    if (!strncmp(u, "data:image/", 11) && (c = strstr(u, ";base64,"))) {
        char ex[8];
        snprintf(ex, sizeof(ex), "%.*s", (int)MIN(strcspn(u + 11, ";"), 4), u + 11);
        u8 *o = un64(c + 8, &n);
        pic = rd_pic(d, o, n, ex, 0, 0);
        free(o);
    } else if (doc_dir && *u && *u != '/' && (doc_zip || !strstr(u, "..")) && strcspn(u, ":") >= strcspn(u, "/")) {
        char p[1200], *q = p + (doc_zip ? 0 : snprintf(p, sizeof(p), "%s/", doc_dir));
        unsigned v;
        struct stat st;
        while (*u && *u != '?' && *u != '#' && q < p + sizeof(p) - 1)
            if (*u == '%' && isxdigit((u8)u[1]) && isxdigit((u8)u[2]) && sscanf(u + 1, "%2x", &v) == 1 && v) {
                *q++ = v;
                u += 3;
            } else *q++ = *u++;
        *q = 0;
        if (doc_zip) {
            char *b = zip_get(doc_zip, rel_path(doc_dir, p), &n);
            if (b) pic = rd_pic(d, b, n, file_ext(p), 0, 0);
            free(b);
        } else if (!stat(p, &st) && S_ISREG(st.st_mode) && st.st_size < 64 << 20) {
            char *b = read_file(p, &n);
            if (b) pic = rd_pic(d, b, n, file_ext(p), 0, 0);
            free(b);
            if (pic) d->pic[pic - 1].src = strdup(p + strlen(doc_dir) + 1);
        }
    }
    if (pic) {
        struct rpic *g = &d->pic[pic - 1];
        const char *w = attr(k, "width"), *h = attr(k, "height");
        float pw = w ? atof(w) * 0.75f : 0, ph = h ? atof(h) * 0.75f : 0, r = g->h / g->w;
        if (w && strchr(w, '%')) pw = 0;
        if (h && strchr(h, '%')) ph = 0;
        if (pw > 0 || ph > 0) {
            g->w = pw > 0 ? pw : ph / r;
            g->h = ph > 0 ? ph : pw * r;
        }
    }
    return pic;
}

static color col_word(const char *v, int n) {  // "#1a5fd0", "#fff", "rgb(1, 2, 3)", "red"; 0: none of these
    unsigned r, g, b;
    char t[40];
    snprintf(t, sizeof(t), "%.*s", MIN(n, 39), v);
    if (*t == '#' && strspn(t + 1, "0123456789abcdefABCDEF") == 3 && sscanf(t + 1, "%1x%1x%1x", &r, &g, &b) == 3)
        return hex_color(sfmt("%02x%02x%02x", r * 17, g * 17, b * 17), 0);
    if (*t == '#') return hex_color(t, 0);
    if (sscanf(t, "rgb(%u%*[, ]%u%*[, ]%u", &r, &g, &b) == 3 || sscanf(t, "rgba(%u%*[, ]%u%*[, ]%u", &r, &g, &b) == 3)
        return hex_color(sfmt("%02x%02x%02x", MIN(r, 255), MIN(g, 255), MIN(b, 255)), 0);
    static const struct {
        const char *n;
        u32 c;
    } N[] = { { "gray", 0x808080 }, { "grey", 0x808080 }, { "lightgray", 0xD3D3D3 }, { "darkgray", 0xA9A9A9 },
        { "silver", 0xC0C0C0 }, { "maroon", 0x800000 }, { "navy", 0x000080 }, { "teal", 0x008080 },
        { "olive", 0x808000 }, { "purple", 0x800080 }, { "orange", 0xFFA500 }, { "lime", 0x00FF00 },
        { "aqua", 0x00FFFF }, { "fuchsia", 0xFF00FF }, { "brown", 0xA52A2A }, { "pink", 0xFFC0CB },
        { "gold", 0xFFD700 }, { "green", 0x008000 } };
    for (int i = 0; i < LEN(N); i++)
        if (!strcasecmp(t, N[i].n)) return RGB(N[i].c);
    for (int i = 0; i < LEN(MARKERS); i++)
        if (!strcasecmp(t, MARKERS[i].n)) return MARKERS[i].c ? RGB(MARKERS[i].c) : RGB(0x000001);
    return 0;
}

static const char *css_get(const char *s, const char *key, int *n) {  // the value in style="…"
    int k = strlen(key);
    while (s && *s) {
        while (*s == ' ' || *s == ';' || *s == '\n' || *s == '\t' || *s == '\r') s++;
        const char *e = strchrnul(s, ';');
        if (!strncasecmp(s, key, k)) {
            const char *v = s + k;
            while (*v == ' ') v++;
            if (*v == ':') {
                v++;
                while (*v == ' ') v++;
                while (e > v && e[-1] == ' ') e--;
                return *n = e - v, v;
            }
        }
        s = e;
    }
    return NULL;
}

static void css_size(const char *v, struct cattr *a) {
    char *e;
    double z = strtod(v, &e);
    if (e == v || z <= 0) return;
    double pt = !strncmp(e, "pt", 2)                    ? z
        : !strncmp(e, "em", 2) || !strncmp(e, "rem", 3) ? z * a->size / 2
        : *e == '%'                                     ? z * a->size / 200
                                                        : z * .75;
    a->size = CLAMP((int)(pt * 2 + .5), 8, 400);
}

static void h_look(
    struct rdoc *d, const struct node *k, struct cattr *a) {  // what an element says about its text by itself
    const char *s = attr(k, "style"), *v;
    int n;
    if (k->tag == T_font) {
        if ((v = attr(k, "color"))) a->col = col_word(v, strlen(v));
        if ((v = attr(k, "face"))) a->font = rd_font(d, sfmt("%.*s", (int)strcspn(v, ","), v));
        static const u8 Z[] = { 15, 20, 24, 27, 36, 48, 72 };
        if ((v = attr(k, "size")) && isdigit((u8)*v)) a->size = Z[CLAMP(atoi(v), 1, 7) - 1];
    }
    if (!s) return;
    if ((v = css_get(s, "color", &n))) a->col = col_word(v, n);
    if (((v = css_get(s, "background-color", &n)) || (v = css_get(s, "background", &n))) && k->tag != T_td &&
        k->tag != T_th && k->tag != T_tr)
        a->hi = col_word(v, n);
    if ((v = css_get(s, "font-size", &n))) css_size(v, a);
    if ((v = css_get(s, "font-weight", &n)))
        a->fl = !strncmp(v, "bold", 4) || atoi(v) >= 600 ? a->fl | C_BOLD : a->fl & ~C_BOLD;
    if ((v = css_get(s, "font-style", &n))) a->fl = !strncmp(v, "normal", 6) ? a->fl & ~C_ITALIC : a->fl | C_ITALIC;
    if ((v = css_get(s, "text-decoration", &n)) || (v = css_get(s, "text-decoration-line", &n))) {
        if (memmem(v, n, "underline", 9)) a->fl |= C_UNDER;
        if (memmem(v, n, "line-through", 12)) a->fl |= C_STRIKE;
    }
    if ((v = css_get(s, "vertical-align", &n))) {
        if (!strncmp(v, "super", 5)) a->fl |= C_SUPER;
        if (!strncmp(v, "sub", 3)) a->fl |= C_SUB;
    }
    if ((v = css_get(s, "font-family", &n))) {
        while (*v == '\'' || *v == '"' || *v == ' ') v++, n--;
        int l = 0;
        while (l < n && v[l] != ',' && v[l] != '\'' && v[l] != '"') l++;
        if (l > 0 && l < 40) a->font = rd_font(d, sfmt("%.*s", l, v));
    }
}

static void h_align(struct hx *x, const struct node *k) {  // of the paragraph that is being read
    int n;
    const char *al = css_get(attr(k, "style"), "text-align", &n);
    if (!al) al = attr(k, "align");
    if (x->cur && al)
        x->cur->a.align = !strncasecmp(al, "center", 6)                  ? A_CENTER
            : !strncasecmp(al, "right", 5) || !strncasecmp(al, "end", 3) ? A_RIGHT
            : !strncasecmp(al, "justify", 7)                             ? A_JUSTIFY
                                                                         : 0;
    if (x->cur && k->tag == T_center) x->cur->a.align = A_CENTER;
}

static float style_len(const char *v, float all) {  // points, of 100 % when it is a part; 0: does not say
    char *e;
    double z = v ? strtod(v, &e) : 0;
    if (!v || e == v || z <= 0) return 0;
    static const struct {
        char u[4];
        float pt;
    } U[] = { { "pt", 1 }, { "cm", 72 / 2.54f }, { "mm", 7.2f / 2.54f }, { "in", 72 }, { "em", 11 }, { "rem", 11 },
        { "pc", 12 } };
    if (*e == '%') return z * all / 100;
    for (int i = 0; i < LEN(U); i++)
        if (!strncmp(e, U[i].u, strlen(U[i].u))) return z * U[i].pt;
    return z * .75;
}

static float h_len(const struct node *k, const char *what, float all) {  // width="", height="" or in its style
    int n;
    const char *v = css_get(attr(k, "style"), what, &n);
    float z = style_len(v, all);
    return z > 0 ? z : style_len(attr(k, what), all);
}

static int h_valign(const struct node *k) {
    int n;
    const char *v = css_get(attr(k, "style"), "vertical-align", &n);
    if (!v) v = attr(k, "valign");
    return !v                                                          ? -1
        : !strncasecmp(v, "middle", 6) || !strncasecmp(v, "center", 6) ? VC_MIDDLE
        : !strncasecmp(v, "bottom", 6)                                 ? VC_BOTTOM
                                                                       : VC_TOP;
}

static color h_shade(const struct node *k) {
    const char *v = attr(k, "bgcolor");
    int n;
    if (v) return col_word(v, strlen(v));
    v = css_get(attr(k, "style"), "background-color", &n);
    if (!v) v = css_get(attr(k, "style"), "background", &n);
    return v ? col_word(v, n) : 0;
}

static void h_walk(struct hx *x, struct node *n, struct cattr a, int style, bool pre) {
    if (++x->depth > 150) {
        x->depth--;
        return;
    }
    for (struct node *k = n->first; k; k = k->next) {
        if (k->text_node) {
            struct str s = { 0 };
            bool sp = x->space;
            for (int i = 0; i < k->len; i++) {
                char c = k->text[i];
                if (pre) {
                    if (c == '\n') {
                        if (s.n) rp_add(h_para(x, style), s.b, s.n, a);
                        s.n = 0;
                        h_para(x, style);
                        if (i + 1 < k->len) h_end(x);
                    } else if (c != '\r') put(&s, &c, 1);
                    continue;
                }
                bool w = c == ' ' || c == '\n' || c == '\t' || c == '\r';
                if (w && sp) continue;
                put(&s, w ? " " : &c, 1);
                sp = w;
            }
            if (s.n) {
                rp_add(h_para(x, style), s.b, s.n, a);
                x->space = sp;
            }
            free(s.b);
            continue;
        }
        struct cattr b = a;
        int st = style;
        h_look(x->d, k, &b);
        if (x->cur && x->cur->n && !pre && !x->cell.tbl && !x->cur->a.tab[0] && k->tag != T_table && k->tag != T_img &&
            k->tag != T_div && k->tag != T_figure && k->tag != T_aside && k->tag != T_p) {
            int fn;
            const char *fl = css_get(attr(k, "style"), "float", &fn);
            if (fl && !strncmp(fl, "right", 5)) {
                tab_put(x->cur->a.tab, x->d->pw - x->d->ml - x->d->mr, TS_RIGHT, TL_NONE);
                rp_add(x->cur, "\t", 1, a);
                x->space = true;
            }
        }
        switch (k->tag) {
        case T_head:
        case T_script:
        case T_style:
        case T_title:
        case T_template:
        case T_noscript:
        case T_select:
        case T_textarea: continue;
        case T_b:
        case T_strong:
        case T_th: b.fl |= C_BOLD; break;
        case T_i:
        case T_em:
        case T_cite:
        case T_var:
        case T_abbr: b.fl |= C_ITALIC; break;
        case T_u:
        case T_ins: b.fl |= C_UNDER; break;
        case T_s:
        case T_del:
        case T_strike: b.fl |= C_STRIKE; break;
        case T_sup: b.fl |= C_SUPER; break;
        case T_sub: b.fl |= C_SUB; break;
        case T_mark: b.hi = RGB(0xFFF1A8); break;
        case T_code:
        case T_kbd:
        case T_samp:
        case T_tt:
            if (!pre) {
                b.font = 2;
                b.size = a.size * 0.92f;
                b.hi = RGB(0xF2F4F7);
            }
            break;
        case T_a: {
            const char *u = attr(k, "href");
            if (u && *u && *u != '#' && !(doc_zip && !strchr(u, ':'))) {
                b.link = rd_link(x->d, u);
                b.col = RGB(0x1A5FD0);
                b.fl |= C_UNDER;
            }
            break;
        }
        case T_br:
            rp_add(h_para(x, style), "\v", 1, a);
            x->space = true;
            continue;
        case T_hr: {
            h_end(x);
            struct para *p = rp_new(x->d, 0);
            p->a.rule = 1;
            rd_push(x->d, p);
            continue;
        }
        case T_input: {
            const char *ty = attr(k, "type");
            if (ty && !strcasecmp(ty, "checkbox") && x->level && !(x->cur && x->cur->n)) {
                x->check = true;
                x->checked = attr(k, "checked") != NULL;
                if (x->cur) {
                    x->cur->a.list = LS_CHECK;
                    x->cur->a.checked = x->checked;
                }
            }
            continue;
        }
        case T_image:
        case T_img: {
            const char *t = attr(k, "alt"), *u = attr(k, "src");
            int pic = h_pic(x->d, k);
            if (pic) {
                if (t && *t && strcmp(t, " ")) x->d->pic[pic - 1].alt = strdup(t);
                struct cattr g = a;
                g.pic = pic;
                g.link = 0;
                rp_add(h_para(x, style), "\xEF\xBF\xBC", 3, g);
                x->space = false;
            } else if (u && *u && doc_dir && !doc_zip &&
                (!strncmp(u, "http", 4) || (doc_md && strncmp(u, "data:", 5)))) {
                // not fetched: a sign and its words, with a link to it. The Markdown writer makes a picture of it again
                struct cattr g = a;
                g.link = rd_link(x->d, u);
                g.col = RGB(0x1A5FD0);
                const char *f = strrchr(u, '/');
                f = f ? f + 1 : u;
                char b[300];
                snprintf(b, sizeof(b), "🖼 %.*s", 290, t && *t ? t : *f ? f : u);
                rp_add(h_para(x, style), b, -1, g);
                if (a.link) rp_add(x->cur, " ↗", -1, a);
                x->space = false;
            } else if (t && *t) {
                rp_add(h_para(x, style), t, -1, a);
                x->space = false;
            }
            continue;
        }
        case T_h1:
        case T_h2:
        case T_h3:
        case T_h4:
        case T_h5:
        case T_h6:
            h_end(x);
            st = attr(k, "class") && !strcmp(attr(k, "class"), "title") ? S_TITLE : S_H1 + MIN(k->tag - T_h1, 3);
            b = x->d->st[st].c;
            h_look(x->d, k, &b);
            h_walk(x, k, b, st, false);
            h_align(x, k);
            h_end(x);
            continue;
        case T_pre:
            h_end(x);
            {
                int lv = x->level;
                x->level = 0;
                h_walk(x, k, x->d->st[S_CODE].c, S_CODE, true);
                h_end(x);
                x->level = lv;
            }
            if (x->d->np && x->d->p[x->d->np - 1]->a.style == S_CODE && !x->d->p[x->d->np - 1]->n)
                rp_free(x->d->p[--x->d->np]);
            continue;
        case T_blockquote:
            h_end(x);
            b = x->d->st[S_QUOTE].c;
            h_walk(x, k, b, S_QUOTE, false);
            h_end(x);
            continue;
        case T_ul:
        case T_ol: {
            h_end(x);
            int was = x->list, lst = x->lst, st_ = x->start, lv = MIN(x->level, 9), dn;
            bool item = x->item;
            u8 mk = x->mark[lv];
            const char *ty = attr(k, "type"), *n1 = attr(k, "start"),
                       *ls = css_get(attr(k, "style"), "list-style-type", &dn);
            x->list = k->tag == T_ol ? LS_NUMBER : LS_BULLET;
            x->mark[lv] = 0;
            if (x->list == LS_NUMBER) {
                int kind = ty ? list_letter_kind(ty) : NK_DEC;
                if (ls)
                    kind = !strncmp(ls, "lower-roman", 11) ? NK_ROMAN
                        : !strncmp(ls, "upper-roman", 11)  ? NK_BIGROMAN
                        : !strncmp(ls, "lower-", 6)        ? NK_LOWER
                        : !strncmp(ls, "upper-", 6)        ? NK_UPPER
                        : !strncmp(ls, "decimal-l", 9)     ? NK_ZERO
                                                           : kind;
                x->mark[lv] = ty || ls || lv ? list_mark(kind, NE_DOT, MIN(lv, 8), false) : 0;
                if (!lv || was != LS_NUMBER) x->lst = x->nlst < 60000 ? ++x->nlst : 0;
                x->start = n1 ? CLAMP(atoi(n1), 0, 60000) : 0;
            }
            x->level++;
            h_walk(x, k, a, style, false);
            h_end(x);
            x->level--;
            x->list = was, x->lst = lst, x->start = st_, x->item = item, x->mark[lv] = mk;
            continue;
        }
        case T_li: {
            h_end(x);
            x->check = x->checked = false;
            if (!x->level) x->level = 1, x->list = LS_BULLET;
            const char *nr = attr(k, "value");
            if (nr && x->list == LS_NUMBER) x->start = CLAMP(atoi(nr), 0, 60000);
            x->item = true;
            h_walk(x, k, a, style, false);
            h_end(x);
            x->check = x->item = false;
            continue;
        }
        case T_table:
            if (x->cell.tbl) break;
            {
                h_end(x);
                int cols = 0, row = 0, rows_[32], span_[32];  // of cells that go on in the next rows
                color shade_[32] = { 0 };
                memset(rows_, 0, sizeof(rows_));
#define NUM_OF(Q, N)                       \
    ({                                     \
        const char *v_ = attr(Q, N);       \
        v_ ? CLAMP(atoi(v_), 1, 1000) : 1; \
    })
#define CELLS_OF(R)                                   \
    for (struct node *q = (R)->first; q; q = q->next) \
        if (q->tag == T_td || q->tag == T_th)
                for (struct node *r = k; r; r = next_node(r, k))
                    if (r->tag == T_tr) {
                        int c = 0;
                        CELLS_OF(r) {
                            while (c < 32 && rows_[c] > 0) rows_[c]--, c++;
                            int s_ = MIN(NUM_OF(q, "colspan"), 32), h_ = NUM_OF(q, "rowspan");
                            for (int i = 0; i < s_ && c < 32; i++) rows_[c++] = h_ - 1;
                        }
                        for (int i = c; i < 32; i++)
                            if (rows_[i] > 0) rows_[i]--, c = i + 1;
                        cols = MAX(cols, c);
                    }
                memset(rows_, 0, sizeof(rows_));
                cols = CLAMP(cols, 1, 32);
                struct rtable *t = rd_table(x->d, 0);
                u32 id = t->id;
                t->ncol = cols;
                float room = x->d->pw - x->d->ml - x->d->mr, given[32] = { 0 }, all = h_len(k, "width", room);
                for (int i = 0; i < cols; i++) t->w[i] = room / cols;
                if (!(all > 0)) all = room;
                int nth = 0;
                for (struct node *r = k; r && nth < cols; r = next_node(r, k))
                    if (r->tag == T_col)
                        for (int i = NUM_OF(r, "span"); i > 0 && nth < cols; i--) given[nth++] = h_len(r, "width", all);
                int cn;
                const char *ts = attr(k, "style"), *ml = css_get(ts, "margin-left", &cn),
                           *mr = css_get(ts, "margin-right", &cn), *mm = css_get(ts, "margin", &cn),
                           *ta = attr(k, "align");
                bool la = ml && !strncmp(ml, "auto", 4), ra = mr && !strncmp(mr, "auto", 4);
                const char *cls = attr(k, "class"), *bo = attr(k, "border"), *bs = css_get(ts, "border", &cn);
                t->lines = !((cls && !strcmp(cls, "plain")) || (bo && !strcmp(bo, "0")) ||
                    (bs && (!strncmp(bs, "0", 1) || !strncmp(bs, "none", 4))));
                t->at = (la && ra) || (mm && memmem(mm, MIN(cn, 60), "auto", 4)) || (ta && !strcmp(ta, "center"))
                    ? A_CENTER
                    : la || (ta && !strcmp(ta, "right")) ? A_RIGHT
                                                         : A_LEFT;
                int lv = x->level;
                x->level = 0;
                for (struct node *r = k; r; r = next_node(r, k))
                    if (r->tag == T_tr) {
                        int c = 0, high = (int)clampf(h_len(r, "height", 0) * 2, 0, 6000), rva = h_valign(r);
#define GO_ON                                                                                                      \
    while (c < cols && rows_[c] > 0) {                                                                             \
        rows_[c]--;                                                                                                \
        x->cell =                                                                                                  \
            (struct pattr){ .tbl = id, .row = row, .col = c, .span = span_[c], .shade = shade_[c], .high = high }; \
        h_para(x, 0)->a.vjoin = 1;                                                                                 \
        h_end(x);                                                                                                  \
        c += span_[c];                                                                                             \
    }
                        CELLS_OF(r) {
                            GO_ON
                            if (c >= cols) break;
                            bool h = q->tag == T_th;
                            color sh = h_shade(q);
                            if (!sh) sh = h_shade(r);
                            int span = MIN(NUM_OF(q, "colspan"), cols - c), down = NUM_OF(q, "rowspan");
                            x->cell = (struct pattr){ .tbl = id,
                                .row = row,
                                .col = c,
                                .span = span,
                                .head = h && !row,
                                .shade = sh ? sh
                                    : h     ? RGB(0xEEF1F6)
                                            : 0,
                                .high = high };
                            int va = h_valign(q);
                            x->cell.va = MAX(va >= 0 ? va : rva, 0);
                            if (span == 1 && !(given[c] > 0)) given[c] = h_len(q, "width", all);
                            struct cattr g = a;
                            if (h) g.fl |= C_BOLD;
                            h_look(x->d, q, &g);
                            int was = x->d->np;
                            const char *al = attr(q, "style"), *ah = attr(q, "align");
                            h_walk(x, q, g, 0, false);
                            h_end(x);
                            if (x->d->np == was) {
                                h_para(x, 0);
                                h_end(x);
                            }
                            int n8;
                            al = css_get(al, "text-align", &n8);
                            if (!al) al = ah;
                            if (al)
                                for (int i = was; i < x->d->np; i++)
                                    if (!x->d->p[i]->a.align)
                                        x->d->p[i]->a.align = !strncmp(al, "center", 6) ? A_CENTER
                                            : !strncmp(al, "right", 5)                  ? A_RIGHT
                                                                                        : 0;
                            if (down > 1) {
                                rows_[c] = down - 1;
                                span_[c] = span;
                                shade_[c] = x->cell.shade;
                            }
                            c += span;
                        }
                        GO_ON
                        row++;
                    }
                rd_fit(x->d, id);
                t = rd_table(x->d, id);
                bool known = true;
                float sum = 0;
                for (int i = 0; i < cols; i++) known &= given[i] > 0, sum += given[i];
                for (int i = 0; i < cols && known; i++) t->w[i] = clampf(given[i] * MIN(1, room / sum), 3, 1500);
#undef GO_ON
#undef CELLS_OF
#undef NUM_OF
                x->cell = (struct pattr){ 0 };
                x->level = lv;
                continue;
            }
        case T_p:
        case T_div:
        case T_section:
        case T_article:
        case T_header:
        case T_footer:
        case T_main:
        case T_nav:
        case T_aside:
        case T_address:
        case T_figure:
        case T_figcaption:
        case T_dl:
        case T_dt:
        case T_dd:
        case T_center:
        case T_body:
        case T_details:
        case T_summary: {
            bool keep_ = k->tag == T_p && x->level && x->cur && !x->cur->n;
            if (!keep_) h_end(x);
            const char *cl = attr(k, "class");
            int ps = k->tag == T_figcaption ? S_CAPTION : style;
            if (k->tag == T_p && cl) {
                if (!strcmp(cl, "title")) ps = S_TITLE;
                if (!strcmp(cl, "subtitle")) ps = S_SUBTITLE;
                if (!strcmp(cl, "caption")) ps = S_CAPTION;
            }
            if (ps != style) {
                b = x->d->st[ps].c;
                h_look(x->d, k, &b);
            }
            b.hi = a.hi;
            h_walk(x, k, b, ps, pre);
            h_align(x, k);
            h_end(x);
            continue;
        }
        default: break;
        }
        h_walk(x, k, b, st, pre);
        if (k->tag == T_a || k->tag == T_code) x->space = false;
    }
    x->depth--;
}

static void html_into(struct rdoc *d, const char *s, size_t n) {
    struct arena m = { 0 };
    struct node *r = html_parse(&m, s, n, NULL);
    struct hx x = { .d = d, .space = true };
    for (struct node *k = r; k; k = next_node(k, r))
        if (k->tag == T_title && k->first && k->first->text_node && !*d->title)
            snprintf(d->title, sizeof(d->title), "%.*s", k->first->len, k->first->text);
    h_walk(&x, r, d->st[0].c, 0, false);
    h_end(&x);
    arena_free(&m);
}

void doc_html_in(struct rdoc *d, const char *s, size_t n, struct zipf *z, const char *dir) {
    doc_zip = z;
    doc_dir = dir;
    html_into(d, s, n);
    doc_zip = NULL;
    doc_dir = NULL;
}

void doc_markdown(struct rdoc *d, const char *t) {
    char *h = markdown_html(t, strlen(t));
    html_into(d, h, strlen(h));
    free(h);
}

// ---- rtf, reading -------------------------------------------------------------------------------
enum { R_BODY, R_SKIP, R_FONTS, R_COLORS, R_PICT, R_STYLES, R_LIST, R_BAND, R_FIELD, R_SHAPE };  // where text goes

struct rstate {
    struct cattr a;
    struct pattr p;
    int to, uc, f;
    bool intbl, drop;
};

struct rtf {
    struct rdoc *d;
    struct rstate s[128];
    int sp;
    struct para *p;
    struct str t, name, mark, field, pic, band;
    int cp;        // the code page
    u16 fcp[256];  // of a font, 0: the same
    int font[256], face, deff;
    color col[256];
    int nc, r, g, b;
    struct {
        int style, font;
    } sty[256];
    int cur_style, nib, skip, level, ls;
    int count[64][9];  // of the lists, to see which entries start again
    const char *ext;
    float pw, ph;
    u32 hi, tbl;
    int row, cell, ncx;
    float cx[33], left;
    color cs[33];
    u8 mg[33], va[33];  // mg 1: joined to the left, 2: to the cell above
    int tall;           // the least height of the row
    float pad, side;    // of the cells, -1: not said
    struct tcell *tc;
    int ntc, over;  // tc: the cells of the table so far; over: some are joined
    bool foot, lines, head, seen[S_FIXED];
    int grid;            // number of the colour of the lines
    int stop, lead, at;  // of the next place of a tab; at: where the table stands
    int sl, edge;        // distance of the lines, the sides of a paragraph whose line is being described
    // a footnote (1) or a text box (2) that is being read, the level of its group, the paragraph it interrupts
    int aside, aside_sp, from;
    struct para *keep;
    bool ref;
    struct aside notes, sides;
};

static void rtf_table_end(struct rtf *x) {
    if (x->tbl && x->ntc) {
        tbl_grid(x->d, x->tbl, x->tc, x->ntc);
        if (x->over) tbl_empty(x->d, x->tbl);
    }
    x->tbl = x->ntc = x->over = 0;
}

static void rtf_flush(struct rtf *x) {
    if (x->t.n) rp_add(x->p, x->t.b, x->t.n, x->s[x->sp].a);
    x->t.n = 0;
}

static void rtf_para(struct rtf *x, bool cell) {
    rtf_flush(x);
    struct rstate *s = &x->s[x->sp];
    struct para *p = x->p;
    bool brk = p->a.page_break;
    struct rdoc *d = x->d;
    p->a = s->p;
    p->a.page_break |= brk;
    if (!p->n) p->r[0].a = s->a;
    int st = p->a.style;
    if (x->mark.n) {
        p->a.level = x->level;
        p->a.left = p->a.first = 0;
        int *was = x->count[x->ls & 63], l0 = p->a.level, v = list_parse(x->mark.b, was[l0], &p->a), l = p->a.level;
        if (v) {
            if (v != was[l] + 1) p->a.start = v;
            p->a.lst = x->ls ? x->ls : 0;
            was[l] = v;
            for (int k = l + 1; k < 9; k++) was[k] = 0;
            if (d->st[st].outline) p->a.mark = p->a.mark == (NK_ALL | NE_NONE << 4) ? 0 : p->a.mark;
        }
        x->mark.n = 0;
    }
    if (x->aside) p->a.tbl = 0;
    else if (!s->intbl && !cell) rtf_table_end(x);
    else {
        if (!x->tbl) {
            struct rtable *n = rd_table(d, 0);
            n->pad = x->pad >= 0 ? x->pad : 1;
            if (x->side >= 0) n->side = x->side;
            n->at = x->at;
            n->left = x->at ? 0 : clampf(x->left, -100, 600);
            n->lines = x->lines;
            n->grid =
                x->lines && x->grid > 0 && x->grid < x->nc && x->col[x->grid] != RGB(0xB0B5C0) ? x->col[x->grid] : 0;
            x->tbl = n->id;
            x->row = x->cell = 0;
        }
        struct rtable *t = rd_table(d, x->tbl);
        int c = MIN(x->cell, 31);
        if (t->ncol <= c) {
            for (int i = t->ncol; i <= c; i++)
                t->w[i] = i < x->ncx ? MAX(12, x->cx[i] - (i ? x->cx[i - 1] : x->left)) : 90;
            t->ncol = c + 1;
        }
        p->a.tbl = x->tbl;
        p->a.row = x->row;
        p->a.col = c;
        p->a.span = 1;
        p->a.shade = x->cs[c];
        p->a.head = x->head;
        p->a.vjoin = x->mg[c] >> 1;
        p->a.high = x->tall, p->a.va = x->va[c];
        p->a.page_break = 0;
    }
    if (st < S_FIXED && !x->seen[st] && p->n && !p->a.tbl && !p->a.list) {
        x->seen[st] = true;
        d->st[st].c = p->r[0].a;
        d->st[st].c.link = d->st[st].c.pic = 0;
        d->st[st].c.hi = 0;
        d->st[st].p = p->a;
        d->st[st].p.page_break = 0;
    }
    rd_push(d, p);
    if (!x->aside) {
        for (int i = 0; i < x->sides.n && p->a.tbl; i++) {
            struct pattr *q = &x->sides.p[i]->a;
            q->tbl = p->a.tbl, q->row = p->a.row, q->col = p->a.col, q->span = p->a.span, q->shade = p->a.shade,
            q->high = p->a.high, q->va = p->a.va;
        }
        aside_put(d, &x->sides, 0);
    }
    x->p = rp_new(d, 0);
    x->p->r[0].a = s->a;
}

static void rtf_aside(struct rtf *x, int kind) {  // a note or a box begins; it ends with its group
    struct rstate *q = &x->s[x->sp];
    if (x->aside) {
        q->to = R_SKIP;
        return;
    }
    x->aside = kind;
    x->aside_sp = x->sp;
    x->from = x->d->np;
    x->keep = x->p;
    x->ref = false;
    q->to = R_BODY;
    q->p = (struct pattr){ .line = 1 };
    q->intbl = false;
    x->p = rp_new(x->d, 0);
    x->p->r[0].a = q->a;
    x->notes.count += kind == 1;
}

static void rtf_aside_end(struct rtf *x) {
    if (x->p->n || x->t.n) rtf_para(x, false);
    rp_free(x->p);
    x->p = x->keep;
    if (x->aside == 1 && !x->ref && x->d->np > x->from) note_mark(x->d->p[x->from], sfmt("%d", x->notes.count));
    aside_take(x->d, x->aside == 1 ? &x->notes : &x->sides, x->from);
    x->aside = 0;
}

static void rtf_put(struct rtf *x, const char *s, int n) {
    struct rstate *q = &x->s[x->sp];
    if (q->drop) return;
    struct str *o = q->to == R_BODY             ? &x->t
        : q->to == R_LIST                       ? &x->mark
        : q->to == R_FIELD                      ? &x->field
        : q->to == R_BAND                       ? &x->band
        : q->to == R_FONTS || q->to == R_STYLES ? &x->name
                                                : NULL;
    if (o) put(o, s, n);
}

static void rtf_char(struct rtf *x, u32 c) {
    struct rstate *q = &x->s[x->sp];
    if (q->to == R_FONTS && c == ';') {
        if (x->name.n) {
            char *g = x->name.b;
            while (*g == ' ') g++;
            x->font[x->face] = rd_font(x->d, g);
        }
        x->name.n = 0;
        return;
    }
    if (q->to == R_STYLES && c == ';') {
        char *g = x->name.n ? x->name.b : "";
        while (*g == ' ') g++;
        int st = 0;
        for (int i = 0; i < S_FIXED; i++)
            if (!strcasecmp(g, FIXED[i])) st = i;
        x->sty[x->cur_style].style = st;
        x->name.n = 0;
        return;
    }
    if (q->to == R_COLORS) {
        if (c == ';' && x->nc < 256) {
            u32 v = (x->r & 255) << 16 | (x->g & 255) << 8 | (x->b & 255);
            x->col[x->nc] = !x->nc ? 0 : v ? RGB(v) : RGB(0x000001);  // the first one is the usual one
            x->nc++;
            x->r = x->g = x->b = 0;
        }
        return;
    }
    if (q->to == R_PICT) {
        int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 87 : c >= 'A' && c <= 'F' ? c - 55 : -1;
        if (h < 0) return;
        if (x->nib < 0) x->nib = h;
        else {
            char b = x->nib << 4 | h;
            put(&x->pic, &b, 1);
            x->nib = -1;
        }
        return;
    }
    char b[8];
    rtf_put(x, b, utf8_put(b, c));
}

static void rtf_close(struct rtf *x) {
    struct rstate *s = &x->s[x->sp], *up = x->sp ? s - 1 : s;
    rtf_flush(x);
    if (x->aside && x->sp == x->aside_sp) rtf_aside_end(x);
    if (s->to == R_PICT && up->to != R_PICT) {
        int k = x->pic.n ? rd_pic(x->d, x->pic.b, x->pic.n, x->ext, x->pw, x->ph) : 0;
        if (k) {
            struct cattr a = up->a;
            a.pic = k;
            a.link = 0;
            if (up->to == R_BODY) rp_add(x->p, "\xEF\xBF\xBC", 3, a);
        } else x->d->lost |= LOST_SHAPES;
        x->pic.n = 0;
        x->nib = -1;
    }
    if (s->to == R_FIELD && up->to != R_FIELD) {
        const char *f = x->field.n ? x->field.b : "", *u = strstr(f, "HYPERLINK");
        if (u && (u = strchr(u, '"'))) {
            char b[1000];
            snprintf(b, sizeof(b), "%.*s", (int)MIN(strcspn(u + 1, "\""), 990), u + 1);
            up->a.link = rd_link(x->d, b);
        } else {
            const char *w = strstr(f, "NUMPAGES") ? "{pages}"
                : strstr(f, "PAGE")               ? "{page}"
                : strstr(f, "TITLE")              ? "{title}"
                : strstr(f, "DATE")               ? "{date}"
                                                  : NULL;
            if (up->to == R_BAND && w) {
                put(&x->band, w, -1);
                up->drop = true;
            } else if (!u) x->d->lost |= LOST_FIELDS;
        }
        x->field.n = 0;
    }
    if (s->to == R_BAND && up->to != R_BAND) {
        char *o = x->foot ? x->d->foot : x->d->head;
        if (x->band.n) snprintf(o, 200, "%s", x->band.b);
        x->band.n = 0;
    }
    if (x->sp) x->sp--;
}

static u32 rtf_letter(const struct rtf *x, u8 c) {
    const struct rstate *q = &x->s[x->sp];
    int cp = x->fcp[q->to == R_FONTS ? x->face : q->f];
    return cp_char(cp ? cp : x->cp, c);
}

static int rtf_load(struct rdoc *d, const char *s, size_t n) {
    struct rtf *x = calloc(1, sizeof(*x));
    x->d = d;
    x->nib = -1;
    x->ext = "png";
    x->s[0] = (struct rstate){ .a = { .size = 24, .font = 1 }, .p = { .line = 1 }, .uc = 1 };
    x->deff = -1;
    x->p = rp_new(d, 0);
    x->p->r[0].a = x->s[0].a;
    size_t i = 0;
    int skip = 0;
    x->cp = 1252;
    while (i < n) {
        struct rstate *q = &x->s[x->sp];
        char c = s[i++];
        if (c == '{') {
            rtf_flush(x);
            if (x->sp < 127) {
                x->s[x->sp + 1] = *q;
                x->sp++;
            }
            continue;
        }
        if (c == '}') {
            rtf_close(x);
            skip = 0;
            continue;
        }
        if (c == '\n' || c == '\r') continue;
        if (c != '\\') {
            if (skip) {
                skip--;
                continue;
            }
            if ((u8)c >= 32) rtf_char(x, rtf_letter(x, c));
            continue;
        }
        if (i >= n) break;
        c = s[i];
        if (!isalpha((u8)c)) {
            i++;
            if (c == '\'' && i + 1 < n) {
                char h[3] = { s[i], s[i + 1], 0 };
                i += 2;
                if (skip) skip--;
                else {
                    u32 v = rtf_letter(x, strtoul(h, NULL, 16));
                    if (v) rtf_char(x, v);
                }
            } else if (c == '*') {
                size_t k = i;
                while (k < n && s[k] == ' ') k++;
                if (strncmp(s + MIN(k, n), "\\fldinst", 8) && strncmp(s + MIN(k, n), "\\footnote", 9) &&
                    strncmp(s + MIN(k, n), "\\shppict", 8) && q->to != R_SHAPE)
                    q->to = strncmp(s + MIN(k, n), "\\shpinst", 8) ? R_SKIP : R_SHAPE;
            } else if (c == '~') rtf_put(x, "\xC2\xA0", 2);
            else if (c == '_') rtf_put(x, "\xE2\x80\x91", 3);
            else if ((c == '\n' || c == '\r') && q->to == R_BODY) rtf_para(x, false);
            else if (strchr("\\{}", c)) rtf_char(x, c);
            continue;
        }
        char w[32];
        int l = 0;
        while (i < n && isalpha((u8)s[i])) {
            if (l < 31) w[l++] = s[i];
            i++;
        }
        w[l] = 0;
        bool has = false;
        int v = 1;
        if (i < n && (isdigit((u8)s[i]) || (s[i] == '-' && i + 1 < n && isdigit((u8)s[i + 1])))) {
            has = true;
            v = CLAMP(strtol(s + i, NULL, 10), -1000000, 1000000000);
            i++;
            while (i < n && isdigit((u8)s[i])) i++;
        }
        if (i < n && s[i] == ' ') i++;
#define K(T) if (!strcmp(w, T))
        K("bin") {
            if (has) i += MIN((size_t)MAX(v, 0), n - i);
            continue;
        }
        K("uc") {
            q->uc = CLAMP(v, 0, 8);
            continue;
        }
        K("u") {
            u32 u = (u16)v;
            if (u >= 0xD800 && u < 0xDC00) x->hi = u;
            else {
                if (u >= 0xDC00 && u < 0xE000) u = x->hi ? 0x10000 + ((x->hi - 0xD800) << 10) + (u - 0xDC00) : 0xFFFD;
                x->hi = 0;
                if (u >= 0xF000 && u < 0xF100) u = 0x2022;
                if (u) rtf_char(x, u);
            }
            skip = q->uc;
            continue;
        }
        if (q->to == R_SHAPE) {
            K("shptxt") rtf_aside(x, 2);
            continue;
        }
        if (q->to == R_SKIP) continue;
        K("ansicpg") {
            if (cp_known(v)) x->cp = v;
            continue;
        }
        K("fonttbl") {
            q->to = R_FONTS;
            x->name.n = 0;
            continue;
        }
        K("colortbl") {
            q->to = R_COLORS;
            x->nc = x->r = x->g = x->b = 0;
            continue;
        }
        K("stylesheet") {
            q->to = R_STYLES;
            x->name.n = 0;
            continue;
        }
        K("pict") {
            q->to = R_PICT;
            x->pic.n = 0;
            x->nib = -1;
            x->pw = x->ph = 0;
            x->ext = "png";
            continue;
        }
        K("fldinst") {
            q->to = R_FIELD;
            x->field.n = 0;
            continue;
        }
        K("listtext") {
            q->to = R_LIST;
            x->mark.n = 0;
            continue;
        }
        K("pntext") {
            q->to = R_LIST;
            x->mark.n = 0;
            continue;
        }
        if (!strcmp(w, "header") || !strcmp(w, "footer") || !strcmp(w, "headerr") || !strcmp(w, "footerr")) {
            q->to = R_BAND;
            x->foot = *w == 'f';
            x->band.n = 0;
            continue;
        }
        K("footnote") {
            rtf_aside(x, 1);
            continue;
        }
        static const char *const NO[] = { "info", "headerf", "footerf", "headerl", "footerl", "object", "shprslt",
            "listtable", "listoverridetable", "nonshppict", "pnseclvl", "themedata", "annotation", "bkmkstart",
            "bkmkend", "xe", "tc", "generator", "nonesttables" };
        bool no = false;
        for (int k = 0; k < LEN(NO); k++)
            if (!strcmp(w, NO[k])) no = true;
        if (no) {
            q->to = R_SKIP;
            if (!strcmp(w, "annotation")) d->lost |= LOST_COMMENTS;
            if (!strcmp(w, "object")) d->lost |= LOST_SHAPES;
            continue;
        }
        K("deff") {
            x->deff = CLAMP(v, 0, 255);
            continue;
        }
        if (q->to == R_FONTS) {
            K("f") {
                x->face = CLAMP(v, 0, 255);
                x->fcp[x->face] = 0;
                x->name.n = 0;
            }
            K("fcharset") x->fcp[x->face] = v >= 2 ? cp_of_font(v) : 0;
            continue;
        }
        if (q->to == R_COLORS) {
            K("red") x->r = v;
            K("green") x->g = v;
            K("blue") x->b = v;
            continue;
        }
        if (q->to == R_PICT) {
            K("pngblip") x->ext = "png";
            K("jpegblip") x->ext = "jpg";
            K("emfblip") x->ext = "emf";
            K("wmetafile") x->ext = "wmf";
            K("picwgoal") x->pw = v / 20.0f;
            K("pichgoal") x->ph = v / 20.0f;
            continue;
        }
        if (q->to == R_STYLES) {
            K("s") {
                x->cur_style = CLAMP(v, 0, 255);
                x->sty[x->cur_style].font = x->font[0];
                x->name.n = 0;
            }
            K("sbasedon") if (v >= 0 && v < 256) x->sty[x->cur_style].font = x->sty[v].font;
            K("f") x->sty[x->cur_style].font = x->font[CLAMP(v, 0, 255)];
            continue;
        }
        static const struct {
            const char *w;
            u16 c;
        } SY[] = { { "emdash", 0x2014 }, { "endash", 0x2013 }, { "bullet", 0x2022 }, { "lquote", 0x2018 },
            { "rquote", 0x2019 }, { "ldblquote", 0x201C }, { "rdblquote", 0x201D }, { "emspace", 0x2003 },
            { "enspace", 0x2002 } };
        bool sy = false;
        for (int k = 0; k < LEN(SY); k++)
            if (!strcmp(w, SY[k].w)) {
                rtf_char(x, SY[k].c);
                sy = true;
            }
        if (sy) continue;
        K("tab") {
            rtf_put(x, q->to == R_BAND ? "|" : "\t", 1);
            continue;
        }
        K("chftn") {
            char no[12];
            snprintf(no, sizeof(no), "%d", x->notes.count + (x->aside != 1));
            rtf_flush(x);
            struct cattr a = q->a;
            a.fl |= C_SUPER;
            if (q->to == R_BODY) rp_add(x->p, no, strlen(no), a);
            x->ref = true;
            continue;
        }
        if (q->to == R_BAND) {
            K("chpgn") rtf_put(x, "{page}", 6);
            K("par") rtf_put(x, " ", 1);
            continue;
        }
        if (q->to != R_BODY) continue;
        K("par") {
            rtf_para(x, false);
            continue;
        }
        K("line") {
            rtf_put(x, "\v", 1);
            continue;
        }
        K("cell") {
            if (x->aside) continue;
            rtf_para(x, true);
            x->cell++;
            continue;
        }
        K("row") {
            if (x->aside || !x->tbl) continue;
            x->tc = realloc(x->tc, (x->ntc + 33) * sizeof(*x->tc));
            for (int k = 0; k < x->ncx; k++) {
                x->tc[x->ntc++] = (struct tcell){ x->row, k ? x->cx[k - 1] : x->left, x->cx[k], x->mg[k] & 1 };
                x->over += x->mg[k] & 1;
            }
            x->row++;
            x->cell = 0;
            continue;
        }
        K("trowd") {
            x->ncx = 0;
            x->lines = x->head = false;
            x->grid = 0;
            x->left = x->at = x->tall = 0;
            x->pad = x->side = -1;
            memset(x->va, 0, sizeof(x->va));
            memset(x->cs, 0, sizeof(x->cs));
            memset(x->mg, 0, sizeof(x->mg));
            continue;
        }
        K("trleft") x->left = v / 20.0f;
        K("trqc") x->at = A_CENTER;
        K("trqr") x->at = A_RIGHT;
        K("trhdr") x->head = true;
        K("trrh") x->tall = CLAMP(abs(v) / 10, 0, 6000);
        K("trpaddl") x->side = clampf(v / 20.0f, 0, 60);
        K("trgaph") x->side = x->side >= 0 ? x->side : clampf(v / 20.0f, 0, 60);
        K("trpaddt") x->pad = clampf(v / 20.0f, 0, 40);
        K("clvertalc") x->va[MIN(x->ncx, 32)] = VC_MIDDLE;
        K("clvertalb") x->va[MIN(x->ncx, 32)] = VC_BOTTOM;
        K("clmrg") x->mg[MIN(x->ncx, 32)] |= 1;
        K("clvmrg") x->mg[MIN(x->ncx, 32)] |= 2;
        K("cellx") {
            if (x->ncx < 32) x->cx[x->ncx++] = v / 20.0f;
            continue;
        }
        if (!strncmp(w, "clbrdr", 6)) {
            x->lines = true, x->edge = 0;
            continue;
        }
        K("brdrcf") {
            if (x->edge) x->p->a.ecol = v > 0 && v < x->nc ? x->col[v] : 0;
            else if (x->lines && !x->grid) x->grid = v;
            continue;
        }
        K("clcbpat") {
            x->cs[MIN(x->ncx, 32)] = v > 0 && v < x->nc ? x->col[v] : 0;
            continue;
        }
        if (!strcmp(w, "page") || !strcmp(w, "sect")) {
            rtf_flush(x);
            if (x->p->n) rtf_para(x, false);
            x->p->a.page_break = 1;
            continue;
        }
        rtf_flush(x);
        q = &x->s[x->sp];
        struct cattr *a = &q->a;
        struct pattr *p = &q->p;
        static const struct {
            const char *w;
            int f;
        } FL[] = { { "b", C_BOLD }, { "i", C_ITALIC }, { "ul", C_UNDER }, { "strike", C_STRIKE }, { "super", C_SUPER },
            { "sub", C_SUB } };
        for (int k = 0; k < LEN(FL); k++)
            if (!strcmp(w, FL[k].w)) a->fl = v ? a->fl | FL[k].f : a->fl & ~FL[k].f;
        K("plain") *a = (struct cattr){ .size = 24, .font = x->deff >= 0 ? x->font[x->deff] : 1, .link = a->link },
                   q->f = MAX(x->deff, 0);
        K("ulnone") a->fl &= ~C_UNDER;
        K("nosupersub") a->fl &= ~(C_SUPER | C_SUB);
        K("fs") a->size = CLAMP(v, 4, 800);
        K("f") a->font = x->font[CLAMP(v, 0, 255)], q->f = CLAMP(v, 0, 255);
        K("cf") a->col = v > 0 && v < x->nc && x->col[v] != RGB(0x000001) ? x->col[v] : 0;
        if (!strcmp(w, "highlight") || !strcmp(w, "cb") || !strcmp(w, "chcbpat"))
            a->hi = v > 0 && v < x->nc ? x->col[v] : 0;
        K("pard") {
            *p = (struct pattr){ .line = 1 };
            q->intbl = false;
            x->level = x->ls = 0;
        }
        K("s") if (v >= 0 && v < 256) {
            p->style = x->sty[v].style;
            a->font = x->sty[v].font;
        }
        K("intbl") q->intbl = true;
        K("ilvl") x->level = CLAMP(v, 0, 8);
        K("ls") x->ls = CLAMP(v, 0, 60000);
        K("outlinelevel") if (v < 4 && !p->style) p->style = S_H1 + MAX(v, 0);
        K("cbpat") p->shade = v > 0 && v < x->nc ? x->col[v] : 0;
        K("pagebb") p->page_break = v != 0;
        K("qc") p->align = A_CENTER;
        K("qr") p->align = A_RIGHT;
        K("qj") p->align = A_JUSTIFY;
        K("ql") p->align = 0;
        K("tqc") x->stop = TS_CENTER;
        K("tqr") x->stop = TS_RIGHT;
        K("tqdec") x->stop = TS_POINT;
        if (!strcmp(w, "tldot") || !strcmp(w, "tlmdot")) x->lead = TL_DOTS;
        if (!strcmp(w, "tlul") || !strcmp(w, "tlth") || !strcmp(w, "tleq")) x->lead = TL_LINE;
        K("tlhyph") x->lead = TL_DASHES;
        K("tx") {
            if (v > 0 && v < 40000) tab_put(p->tab, v / 20.0f, x->stop, x->lead);
            x->stop = x->lead = 0;
        }
        K("tb") x->stop = x->lead = 0;
        K("deftab") d->tabs = clampf(v / 20.0f, 4, 400);
        K("li") p->left = clampf(v / 20.0f, 0, 400);
        K("ri") p->right = clampf(v / 20.0f, 0, 400);
        K("fi") p->first = clampf(v / 20.0f, -100, 300);
        K("sb") p->before = clampf(v / 20.0f, 0, 200);
        K("sa") p->after = clampf(v / 20.0f, 0, 200);
        K("sl") {
            x->sl = v;
            p->fix =
                clampf(v ? -v / 20.0f : 0, -400, 400);  // without \\slmult1: at least, or exactly when it is negative
            if (!v) p->line = 1;
        }
        K("slmult") if (v == 1 && x->sl) p->line = clampf(abs(x->sl) / 240.0f, 0.6f, 5), p->fix = 0;
        K("keepn") p->keep |= KP_NEXT;
        K("keep") p->keep |= KP_LINES;
        K("nowidctlpar") p->keep |= KP_LONE;
        K("widctlpar") p->keep &= ~KP_LONE;
        K("htmautsp") d->larger = true;
        K("headery") d->hy = clampf(v / 20.0f, 0, 250);
        K("footery") d->fy = clampf(v / 20.0f, 0, 250);
        K("box") x->edge = EDGE_ALL;
        if (!strncmp(w, "brdr", 4) && strchr("tblr", w[4]) && !w[5]) x->edge = 1 << (strchr("tblr", w[4]) - "tblr");
        if (!strncmp(w, "clbrdr", 6) || !strncmp(w, "trbrdr", 6) || !strcmp(w, "pard")) x->edge = 0;
        if (x->edge && !strncmp(w, "brdr", 4) && w[4] && !strchr("tblrwc", w[4])) {
            if (!strcmp(w, "brdrnone") || !strcmp(w, "brdrnil")) p->edge &= ~x->edge;
            else if (!p->edge) p->edge = x->edge, p->ewide = 3, p->eroom = 1;
            else p->edge |= x->edge;
        }
        if (x->edge && !strcmp(w, "brdrw")) p->ewide = CLAMP(v / 5, 1, 60);
        if (x->edge && !strcmp(w, "brsp")) p->eroom = CLAMP(v / 20, 0, 31);
        K("paperw") d->pw = clampf(v / 20.0f, 100, 3000);
        K("paperh") d->ph = clampf(v / 20.0f, 100, 3000);
        K("margl") d->ml = clampf(v / 20.0f, 0, 250);
        K("margr") d->mr = clampf(v / 20.0f, 0, 250);
        K("margt") d->mt = clampf(v / 20.0f, 0, 250);
        K("margb") d->mb = clampf(v / 20.0f, 0, 250);
        K("titlepg") d->skip_first = true;
#undef K
    }
    rtf_flush(x);
    if (x->aside) rtf_aside_end(x);
    if (x->p->n || x->sides.n) rtf_para(x, false);
    rtf_table_end(x);
    rp_free(x->p);
    notes_put(d, &x->notes);
    free(x->sides.p);
    free(x->tc);
    free(x->t.b);
    free(x->name.b);
    free(x->mark.b);
    free(x->field.b);
    free(x->pic.b);
    free(x->band.b);
    free(x);
    return 0;
}

// ---- text formats, writing ----------------------------------------------------------------------
static void b64(struct str *o, const u8 *p, size_t n) {
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        u32 v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        char b[4] = { A[v >> 18], A[v >> 12 & 63], i + 1 < n ? A[v >> 6 & 63] : '=', i + 2 < n ? A[v & 63] : '=' };
        put(o, b, 4);
    }
}

static const char *(*pic_src)(
    const struct rpic *k);  // XHTML with pictures in files of their own, NULL: HTML with everything inside

// the byte of the tab whose text stands at the right edge, or -1
static int html_right(const struct rdoc *d, const struct para *p) {
    int n = 0, at = -1, last = -1;
    for (int i = 0; i < p->n; i++)
        if (p->s[i] == '\t') n++, at = i;
        else if (p->s[i] == '\v') return -1;
    while (last + 1 < RD_TABS && p->a.tab[last + 1]) last++;
    return at >= 0 && last >= 0 && n <= last + 1 && TAB_HOW(p->a.tab[last]) == TS_RIGHT &&
            TAB_AT(p->a.tab[last]) > (d->pw - d->ml - d->mr) * .7f
        ? at
        : -1;
}

static void html_text(struct rdoc *d, struct str *o, const struct para *p) {
    int at = 0, right = p->a.tab[0] && !p->a.tbl ? html_right(d, p) : -1;
    struct cattr base = d->st[p->a.style].c;
    if (right >= 0) {
        struct para *a = rp_copy(p), *b = rp_copy(p);
        rp_cut(a, right, p->n), rp_cut(b, 0, right + 1);
        a->a.tab[0] = b->a.tab[0] = 0;
        html_text(d, o, a);
        put(o, "<span style=\"float:right\">", -1);
        html_text(d, o, b);
        put(o, "</span>", 7);
        rp_free(a), rp_free(b);
        return;
    }
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        int n = p->r[r].n;
        const char *s = p->s + at;
        at += n;
        if (!n) continue;
        if (a.pic && a.pic <= d->npic) {
            struct rpic *k = &d->pic[a.pic - 1];
            putf(o, "<img width=\"%.0f\" height=\"%.0f\" alt=\"", k->w / 0.75f, k->h / 0.75f);
            if (k->alt) xsafe(o, k->alt, -1);
            put(o, "\" src=\"", -1);
            if (pic_src) putf(o, "%s\"/>", pic_src(k));
            else {
                putf(o, "data:image/%s;base64,", !strcmp(k->ext, "jpg") ? "jpeg" : k->ext);
                b64(o, k->data, k->n);
                put(o, "\">", -1);
            }
            continue;
        }
        struct str c = { 0 };
        if (a.col != base.col && !a.link) putf(&c, "color:#%06X;", rgb6(a.col));
        if (a.hi) putf(&c, "background:#%06X;", rgb6(a.hi));
        if (a.size != base.size) putf(&c, "font-size:%gpt;", a.size / 2.0);
        if (a.font != base.font)
            putf(&c, "font-family:'%s',%s;", d->font[a.font],
                rd_family(d->font[a.font]) == 1       ? "serif"
                    : rd_family(d->font[a.font]) == 2 ? "monospace"
                                                      : "sans-serif");
        if (a.link && a.link <= d->nlink) {
            put(o, "<a href=\"", -1);
            esc(o, d->link[a.link - 1], -1);
            put(o, "\">", -1);
        }
        if (c.n) putf(o, "<span style=\"%s\">", c.b);
        int f = a.fl & ~(base.fl & 3);
        if (a.link) f &= ~C_UNDER;
        static const struct {
            int f;
            const char *t;
        } T_[] = { { C_BOLD, "b" }, { C_ITALIC, "i" }, { C_UNDER, "u" }, { C_STRIKE, "s" }, { C_SUPER, "sup" },
            { C_SUB, "sub" } };
        for (int i = 0; i < 6; i++)
            if (f & T_[i].f) putf(o, "<%s>", T_[i].t);
        int from = 0;
        for (int i = 0; i <= n; i++)
            if (i == n || s[i] == '\v') {
                if (i > from) xsafe(o, s + from, i - from);
                if (i < n) put(o, pic_src ? "<br/>" : "<br>", -1);
                from = i + 1;
            }
        for (int i = 5; i >= 0; i--)
            if (f & T_[i].f) putf(o, "</%s>", T_[i].t);
        if (c.n) put(o, "</span>", 7);
        if (a.link && a.link <= d->nlink) put(o, "</a>", 4);
        free(c.b);
    }
}

void doc_html(struct rdoc *d, struct str *o, int from, int to, const char *(*src)(const struct rpic *k)) {
    pic_src = src;
    if (d->stale) rd_layout(d);
    int open[10], lid[10], no = 0;
    for (int i = from; i < to; i++) {
        struct para *p = d->p[i], *b = i > from ? d->p[i - 1] : NULL, *e = i + 1 < to ? d->p[i + 1] : NULL;
        bool nt = p->a.tbl && (!b || b->a.tbl != p->a.tbl), nr = nt || (p->a.tbl && b->a.row != p->a.row),
             nc = nr || (p->a.tbl && b->a.col != p->a.col), h_ = d->st[p->a.style].outline && !p->a.tbl;
        int in = p->a.tbl || no <= 0 ? 0 : MIN(rd_in_item(d, i), no);  // goes on below an entry of the list
        if (nc || (!p->a.list && !in) || h_)
            while (no) putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
        if (nt) {
            const struct rtable *t = rd_table(d, p->a.tbl);
            put(o, t && !t->lines ? "<table class=\"plain\"" : pic_src ? "<table" : "<table border=\"1\"", -1);
            if (t && t->at) putf(o, " style=\"margin-left:auto%s\">\n", t->at == A_CENTER ? ";margin-right:auto" : "");
            else if (t && t->left > 2) putf(o, " style=\"margin-left:%gpt\">\n", t->left);
            else put(o, ">\n", -1);
            if (t) {
                put(o, "<colgroup>", -1);
                for (int k = 0; k < t->ncol; k++)
                    putf(o, "<col style=\"width:%.4gpt\"%s", t->w[k], pic_src ? "/>" : ">");
                put(o, "</colgroup>\n", -1);
            }
        }
        if (nr) put(o, p->a.high ? sfmt("<tr style=\"height:%gpt\">", p->a.high / 2.0) : "<tr>", -1);
        if (p->a.tbl && p->a.vjoin) {  // belongs to the cell above
            if (!e || e->a.tbl != p->a.tbl || e->a.row != p->a.row) put(o, "</tr>\n", -1);
            if (!e || e->a.tbl != p->a.tbl) put(o, "</table>\n", -1);
            continue;
        }
        const char *al = "";
        bool only = nc && !p->a.list && !d->st[p->a.style].outline &&
            !(e && e->a.tbl == p->a.tbl && e->a.row == p->a.row && e->a.col == p->a.col);
        if (nc) {
            putf(o, "<%s", p->a.head ? "th" : "td");
            if (p->a.span > 1) putf(o, " colspan=\"%d\"", p->a.span);
            int down = 1;
            for (int k = i + 1; k < to && d->p[k]->a.tbl == p->a.tbl && d->p[k]->a.row <= p->a.row + down; k++)
                if (d->p[k]->a.row == p->a.row + down && d->p[k]->a.col == p->a.col) {
                    if (!d->p[k]->a.vjoin) break;
                    down++;
                }
            if (down > 1) putf(o, " rowspan=\"%d\"", down);
            struct str q = { 0 };
            static const char *const AT[] = { "", "text-align:center;", "text-align:right;", "" };
            if (p->a.shade) putf(&q, "background:#%06X;", rgb6(p->a.shade));
            if (p->a.va) put(&q, p->a.va == VC_MIDDLE ? "vertical-align:middle;" : "vertical-align:bottom;", -1);
            if (only) put(&q, AT[p->a.align & 3], -1);
            if (q.n) putf(o, " style=\"%.*s\"", (int)q.n - 1, q.b);
            free(q.b);
            put(o, ">", 1);
        }
        static const char *const AL[] = { "", " style=\"text-align:center\"", " style=\"text-align:right\"",
            " style=\"text-align:justify\"" };
        if (!only) al = AL[p->a.align & 3];
        int s = p->a.style, h = d->st[s].outline;
        if (p->a.rule) put(o, pic_src ? "<hr/>\n" : "<hr>\n", -1);
        else if (in) {
            while (no > in) putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
            putf(o, "<p%s>", al);
            html_text(d, o, p);
            put(o, "</p>\n", -1);
        } else if (p->a.list && !h_) {
            int lv = MIN(p->a.level + 1, 9);
            bool fresh = false;
            while (no > lv) putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
            if (no == lv && (open[no - 1] != (p->a.list == LS_NUMBER) || (open[no - 1] && lid[no - 1] != p->lid)))
                putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
            else if (no == lv) put(o, "</li>\n", -1);
            while (no < lv) {
                open[no] = p->a.list == LS_NUMBER;
                lid[no] = p->lid;
                fresh = true;
                putf(o, "<%s", open[no] ? "ol" : "ul");
                if (open[no] && no + 1 == lv) {
                    char ty = list_letter(list_kind(&p->a, false));
                    if (ty != '1') putf(o, " type=\"%c\"", ty);
                    if (p->num != 1) putf(o, " start=\"%d\"", p->num);
                }
                no++;
                put(o, ">", 1);
                if (no < lv) put(o, "<li>", 4);
            }
            if (p->a.start && !fresh) putf(o, "<li value=\"%d\">", p->num);
            else put(o, "<li>", 4);
            if (p->a.list == LS_CHECK)
                putf(o,
                    pic_src ? "<input type=\"checkbox\"%s disabled=\"disabled\"/> "
                            : "<input type=\"checkbox\"%s disabled> ",
                    p->a.checked ? pic_src ? " checked=\"checked\"" : " checked" : "");
            html_text(d, o, p);
        } else if (s == S_CODE) {
            if (!b || b->a.style != S_CODE || nc) put(o, "<pre>", 5);
            html_text(d, o, p);
            put(o,
                e && e->a.style == S_CODE && !(p->a.tbl != e->a.tbl || p->a.col != e->a.col || p->a.row != e->a.row)
                    ? "\n"
                    : "</pre>\n",
                -1);
        } else if (h) {
            if (pic_src) putf(o, "<h%d id=\"h%d\"%s>", h, i, al);
            else putf(o, "<h%d%s>", h, al);
            if (p->a.list) putf(o, "%s ", p->mark);
            html_text(d, o, p);
            putf(o, "</h%d>\n", h);
        } else if (s == S_QUOTE) {
            put(o, "<blockquote>", -1);
            html_text(d, o, p);
            put(o, "</blockquote>\n", -1);
        } else if (p->a.tbl && !al[0]) {
            html_text(d, o, p);
            if (e && e->a.tbl == p->a.tbl && e->a.row == p->a.row && e->a.col == p->a.col)
                put(o, pic_src ? "<br/>" : "<br>", -1);
        } else if (s == S_TITLE) {
            putf(o, "<h1 class=\"title\"%s>", al);
            html_text(d, o, p);
            put(o, "</h1>\n", -1);
        } else {
            putf(o, "<p%s%s>",
                s == S_SUBTITLE      ? " class=\"subtitle\""
                    : s == S_CAPTION ? " class=\"caption\""
                                     : "",
                al);
            html_text(d, o, p);
            put(o, "</p>\n", -1);
        }
        if (p->a.tbl) {
            bool ec = !e || e->a.tbl != p->a.tbl || e->a.row != p->a.row || e->a.col != p->a.col,
                 er = !e || e->a.tbl != p->a.tbl || e->a.row != p->a.row, et = !e || e->a.tbl != p->a.tbl;
            if (ec) {
                while (no) putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
                putf(o, "</%s>", p->a.head ? "th" : "td");
            }
            if (er) put(o, "</tr>\n", -1);
            if (et) put(o, "</table>\n", -1);
        }
    }
    while (no) putf(o, "</li></%s>\n", open[--no] ? "ol" : "ul");
    pic_src = NULL;
}

static int html_save(struct rdoc *d, const char *path) {
    struct str o = { 0 };
    put(&o, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>", -1);
    esc(&o, *d->title ? d->title : base_name(path), -1);
    putf(&o,
        "</title>\n<style>body{max-width:44em;margin:2em auto;padding:0 1em;font:%gpt/1.45 '%s',sans-serif}table{border-collapse:collapse}td,th{border:1px solid #bbb;padding:4px 8px;vertical-align:top;text-align:left}td p,th p{margin:0}.plain td,.plain th{border:0}pre{background:#f2f4f7;padding:8px}blockquote{border-left:3px solid #ccc;margin-left:0;padding-left:1em;color:#475467}.title{font-size:26pt;font-weight:bold}.subtitle{font-size:14pt;color:#667085}.caption{font-size:9pt;font-style:italic}</style></head><body>\n",
        d->st[0].c.size / 2.0, d->font[d->st[0].c.font]);
    doc_html(d, &o, 0, d->np, NULL);
    put(&o, "</body></html>\n", -1);
    int r = write_file(path, o.b, o.n);
    free(o.b);
    return r;
}

// ---- PDF ----------------------------------------------------------------------------------------
void doc_pages(struct rdoc *d, struct pdf *f) {
    d->stale = true;
    rd_layout(d);
    color ink = d->ink;
    float step = d->ph + d->gap;
    for (int g = 0; g < d->npages; g++) {
        struct canvas *c = pdf_page(f, d->pw, d->ph);
        float y = -g * step;
        rd_draw(c, d, 0, y, 1, g * step, g * step + d->ph, false);
        doc_band(c, d, g, 0, 0, 1, 0);
        for (int i = 0; i < d->np; i++) {
            struct para *p = d->p[i];
            if (!p->nl || p->l[0].y > (g + 1) * step || p->l[p->nl - 1].y + p->l[p->nl - 1].h < g * step) continue;
            if (d->st[p->a.style].outline && p->n && rd_page_of(d, p->l[0].y) == g) {
                char *t = strdup(sfmt("%s%s%.*s", p->mark, *p->mark ? " " : "", MIN(p->n, 400), p->s));
                for (char *q = t; *q; q++)
                    if (*q == '\v') *q = ' ';
                pdf_mark(f, d->st[p->a.style].outline, t, p->l[0].y - g * step);
                free(t);
            }
        }
        for (int i = 0; i < d->np; i++) {
            struct para *p = d->p[i];
            bool any = false;
            for (int r = 0; r < p->nr; r++) any |= p->r[r].a.link;
            if (!any) continue;
            struct rpos was = d->c, wa = d->a;
            int at = 0;
            for (int r = 0; r < p->nr; r++) {
                int from = at, to = at + p->r[r].n;
                at = to;
                if (!p->r[r].a.link || p->r[r].a.link > d->nlink) continue;
                for (int k = 0; k < p->nl; k++) {
                    struct rline *l = &p->l[k];
                    if (rd_page_of(d, l->y) != g || l->b <= from || l->a >= to) continue;
                    d->c = (struct rpos){ i, MAX(from, l->a) };
                    float x0 = rd_caret(d).x, x1;
                    if (to >= l->b) x1 = p->x + l->x + l->w;
                    else {
                        d->c.i = to;
                        x1 = rd_caret(d).x;
                    }
                    if (x1 > x0) pdf_link(f, R(x0, l->y - g * step, x1 - x0, l->h), d->link[p->r[r].a.link - 1]);
                }
            }
            d->c = was;
            d->a = wa;
        }
    }
    d->ink = ink;
}

int doc_pdf(struct rdoc *d, const char *path) {
    struct pdf *f = pdf_new(*d->title ? d->title : base_name(path));
    pdf_to(f, path);
    doc_pages(d, f);
    return pdf_save(f, path);
}

// ---- opening and saving -------------------------------------------------------------------------
bool is_page(const char *s, size_t n) {
    size_t m = 0;
    bool wide = n > 2 && (u8)s[0] >= 0xFE && (u8)s[1] >= 0xFE;
    char *u = to_utf8(s, MIN(n, 3000), NULL, wide ? "" : "text/plain", &m), *p = u;
    bool yes = false;
    for (;;) {
        while (isspace((u8)*p)) p++;
        if (!strncmp(p, "<?", 2)) p = strstr(p, "?>");
        else if (!strncmp(p, "<!--", 4)) p = strstr(p, "-->");
        else break;
        if (!p) break;
        p += *p == '?' ? 2 : 3;
    }
    static const char *const W[] = { "<!doctype html", "<html", "<head", "<body", "<table", "<meta", "<style" };
    for (int i = 0; p && i < LEN(W); i++) yes |= !strncasecmp(p, W[i], strlen(W[i]));
    free(u);
    return yes;
}

int doc_load(struct rdoc *d, const char *path, char *err, int en) {
    size_t n;
    char *b = read_file(path, &n);
    if (!b) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    int r = 0;
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) *sl = 0;
    else strcpy(dir, ".");
    doc_dir = dir;
    if (n > 4 && !memcmp(b, "PK\3\4", 4)) {
        struct zipf *z = zip_open(b, n);
        if (!z) {
            snprintf(err, en, "The file is damaged.");
            r = -1;
        } else {
            char *m = zip_get(z, "content.xml", NULL), *o = m ? NULL : zip_get(z, "META-INF/container.xml", NULL);
            r = m ? odt_load(d, z, err, en) : o ? epub_load(d, z, err, en) : docx_load(d, z, err, en);
            free(m);
            free(o);
            zip_close(z);
        }
    } else if (n > 5 && !memcmp(b, "{\\rtf", 5)) r = rtf_load(d, b, n);
    else if (n > 8 && !memcmp(b, "\xD0\xCF\x11\xE0", 4)) r = doc97_load(d, (const u8 *)b, n, err, en);
    else if (n && memchr(b, 0, MIN(n, 8000)) && !(n > 2 && (u8)b[0] >= 0xFE && (u8)b[1] >= 0xFE && b[0] != b[1])) {
        snprintf(err, en, "This is not a document that Writer can read.");
        r = -1;
    } else if (ext_in(path, "html htm xhtml") || is_page(b, n)) {
        size_t m;
        char *u = to_utf8(b, n, NULL, "text/html", &m);
        html_into(d, u, m);
        free(u);
    } else if (ext_in(path, "md markdown")) {
        doc_md = true;
        doc_markdown(d, b);
        doc_md = false;
    } else {
        size_t m;
        char *u = to_utf8(b, n, NULL, "text/plain", &m);
        const char *s = u;
        while (*s) {
            int l = strcspn(s, "\n"), m = l;
            if (m && s[m - 1] == '\r') m--;
            struct para *p = rp_new(d, 0);
            p->a.after = 0;
            if (m) rp_add(p, s, m, d->st[0].c);
            rd_push(d, p);
            s += l;
            if (*s) s++;
        }
        free(u);
    }
    doc_dir = NULL;
    free(b);
    if (!r) rd_ready(d), rd_bands_fit(d);
    return r;
}

int doc_save(struct rdoc *d, const char *path, char *err, int en) {
    int r;
    if (ext_in(path, "pdf")) r = doc_pdf(d, path);
    else if (ext_in(path, "html htm")) r = html_save(d, path);
    else if (ext_in(path, "md markdown")) r = md_save(d, path);
    else if (ext_in(path, "txt text")) r = txt_save(d, path);
    else
        r = ext_in(path, "odt")    ? odt_save(d, path)
            : ext_in(path, "rtf")  ? rtf_save(d, path)
            : ext_in(path, "epub") ? epub_save(d, path)
                                   : docx_save(d, path);
    if (r) snprintf(err, en, "%s", strerror(errno));
    return r;
}

static const char *title_of(struct rdoc *d) {  // the title, or the first heading
    if (*d->title) return d->title;
    static char b[200];
    *b = 0;
    for (int i = 0; i < d->np && !*b; i++)
        if (d->p[i]->n && (d->p[i]->a.style == S_TITLE || d->st[d->p[i]->a.style].outline))
            snprintf(b, sizeof(b), "%s", d->p[i]->s);
    for (char *q = b; *q; q++)
        if (*q == '\v' || *q == '\t') *q = ' ';
    return b;
}

// {page} and so on at s: what stands there on a page and how long the word is, NULL: nothing of that kind
static const char *band_field(struct rdoc *d, const char *s, int page, int *n, char o[64]) {
    static const char *const F[] = { "{page}", "{pages}", "{title}", "{date}" };
    int k = 0;
    while (k < 4 && strncmp(s, F[k], strlen(F[k]))) k++;
    if (k == 4) return NULL;
    *n = strlen(F[k]);
    if (k == 2) return title_of(d);
    time_t now = time(NULL);
    struct tm m;
    localtime_r(&now, &m);
    if (k == 3) strftime(o, 64, "%d %B %Y", &m);
    else snprintf(o, 64, "%d", k ? d->npages : page + 1);
    return o;
}

struct rdoc *rd_band_doc(struct rdoc *d, int k, int page) {
    struct rdoc *b = malloc(sizeof(*b));
    if (!b) abort();
    *b = *d;
    memset(b->band, 0, sizeof(b->band));
    b->p = NULL, b->np = 0, b->u = NULL, b->nu = b->at = b->saved = 0, b->cell = NULL, b->ncell = 0;
    b->ph = b->mt = b->mb = 0;
    b->c = b->a = (struct rpos){ 0, 0 };
    for (int i = 0; i < d->band[k].np; i++) {
        struct para *p = d->band[k].p[i], *q = rp_copy(p);
        if (p->n && memchr(p->s, '{', p->n)) {
            rp_cut(q, 0, q->n);
            for (int r = 0, at = 0; r < p->nr; at += p->r[r++].n)
                for (int from = at, i_ = at; i_ < at + p->r[r].n;) {
                    char o[64];
                    int n = 1;
                    const char *w = p->s[i_] == '{' ? band_field(d, p->s + i_, page, &n, o) : NULL;
                    if (w && i_ > from) rp_add(q, p->s + from, i_ - from, p->r[r].a);
                    if (w) rp_add(q, w, strlen(w), p->r[r].a), from = i_ + n;
                    i_ += n;
                    if (i_ >= at + p->r[r].n && from < at + p->r[r].n)
                        rp_add(q, p->s + from, at + p->r[r].n - from, p->r[r].a);
                }
        }
        rd_push(b, q);
    }
    b->stale = true;
    rd_layout(b);
    return b;
}

void rd_band_text(
    struct rdoc *d, int k, char o[200]) {  // "left|centre|right" of a header or footer, pictures and looks are left out
    size_t n = 0;
    *o = 0;
    for (int i = 0; i < d->band[k].np; i++) {
        struct para *p = d->band[k].p[i];
        int bars = p->a.align == A_CENTER ? 1 : p->a.align == A_RIGHT ? 2 : 0;
        if (!p->n) continue;
        if (n && n < 198) o[n++] = ' ';
        for (; bars && !strchr(o, '|') && n < 198; bars--) o[n++] = '|', o[n] = 0;
        for (int c = 0; c < p->n && n < 198; c++)
            if (p->s[c] == '\t') o[n++] = '|';
            else if (!memcmp(p->s + c, "\xEF\xBF\xBC", MIN(3, p->n - c))) c += 2;
            else o[n++] = p->s[c] == '\v' ? ' ' : p->s[c];
        o[n] = 0;
    }
    while (n && (o[n - 1] & 0xC0) == 0x80) o[--n] = 0;
    if (n && (u8)o[n - 1] >= 0xC0) o[--n] = 0;
}

void rd_band_drop(struct rdoc *d) {  // back to simple ones
    for (int k = 0; k < 4; k++) {
        for (int i = 0; i < d->band[k].np; i++) rp_free(d->band[k].p[i]);
        free(d->band[k].p);
        d->band[k] = (struct rband){ 0 };
    }
}

void rd_band_end(struct rdoc *b) {
    for (int i = 0; i < b->np; i++) rp_free(b->p[i]);
    free(b->p);
    free(b->cell);
    free(b);
}

void rd_bands_fit(struct rdoc *d) {
    if (d->ph <= 0) return;
    for (int k = 0; k < 4; k++) {
        if (!d->band[k].np || d->firm & 1 << (k & 1) || (k > 1 && !d->skip_first)) continue;
        struct rdoc *b = rd_band_doc(d, k, 0);
        float need = MIN((k & 1 ? d->fy : d->hy) + b->height, d->ph * 0.4f);
        if (k & 1) d->mb = MAX(d->mb, need);
        else d->mt = MAX(d->mt, need);
        rd_band_end(b);
    }
    d->stale = true;
}

// header and footer of a page whose corner is at x,y; ink 0 = that of the text
void doc_band(struct canvas *c, struct rdoc *d, int page, float x, float y, float z, color ink) {
    if (d->ph <= 0) return;
    for (int f = 0; f < 2; f++) {
        bool first = d->skip_first && !page;
        int band = first ? BD_HEAD1 + f : BD_HEAD + f;
        if (d->band[band].np) {
            struct rdoc *b = rd_band_doc(d, band, page);
            if (ink) b->ink = ink;
            rd_draw(c, b, x, y + (f ? d->ph - d->fy - b->height : d->hy) * z, z, 0, b->height + 1, false);
            rd_band_end(b);
            continue;
        }
        const char *s = f ? d->foot : d->head;
        if (!*s || first) continue;
        char t[3][400] = { "", "", "" };
        int k = 0;
        size_t n = 0;
        while (*s) {
            char o[64];
            int l = 1;
            const char *w = band_field(d, s, page, &l, o);
            if (*s == '|') {
                if (k < 2) k++, n = 0;
                s++;
                continue;
            }
            if (w) n += snprintf(t[k] + n, sizeof(t[k]) - n, "%s", w);
            else if (n + 1 < sizeof(t[k])) t[k][n++] = *s, t[k][n] = 0;
            n = MIN(n, sizeof(t[k]) - 1);
            s += l;
        }
        float h = 14,
              ty = f    ? d->fy > 0 ? d->ph - d->fy - h : d->ph - d->mb / 2 - h / 2
            : d->hy > 0 ? d->hy
                        : d->mt / 2 - h / 2;
        struct rect r = R(x + d->ml * z, y + ty * z, (d->pw - d->ml - d->mr) * z, h * z);
        int face = rd_face(d, &(struct cattr){ .font = d->st[0].c.font });
        static const int A[] = { A_LEFT, A_CENTER, A_RIGHT };
        for (int i = 0; i < 3; i++)
            if (*t[i]) text_in(c, r, A[i], face, 9 * z, t[i], ink ? ink : d->ink ? d->ink : RGB(0x14171F));
    }
}
