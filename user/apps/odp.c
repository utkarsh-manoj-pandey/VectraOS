// SPDX-License-Identifier: GPL-3.0-or-later
// Writes presentations as OpenDocument (odp); odpin.c reads them.
//
// Every layout of a design becomes a master page with its background, its decoration and its places. How a text looks
// is written in full with every paragraph, so that it does not depend on what a program makes of the styles of places.
#include "convert.h"
#include "deck.h"
#include "odf.h"
#include "pdfdoc.h"

struct wr {
    struct odf f;
    struct deck *d;
    struct str named;  // colours that change and pictures that fill: they belong to office:styles
    struct {
        color a, b;
        int deg;
    } *grad;
    const void **fill;
    int ngrad, nfill, nobj;
    const struct layout *l;
};

static const char *len(double v) {  // a length in points, never as 1e-05
    static char b[16][28];
    static int at;
    char *s = b[at = (at + 1) & 15];
    snprintf(s, 24, "%.3f", isfinite(v) ? CLAMP(v, -1e6, 1e6) : 0);
    char *e = s + strlen(s);
    while (e[-1] == '0') *--e = 0;
    if (e[-1] == '.') *--e = 0;
    if (!strcmp(s, "-0")) strcpy(s, "0");
    return strcat(s, "pt");
}

static int seen(color c) { return lround((c >> 24) / 2.55); }  // how opaque, in percent

static color ink_in(const struct rdoc *t, const struct cattr *a) {
    return a->col ? a->col : t->ink ? t->ink : RGB(0x14171F);
}

// ---- how things are filled and drawn ----------------------------------------------------------------
static void fill_out(struct wr *w, struct str *g, color a, color b, float dir) {
    int op = seen(a);
    if (!op && !b) {
        put(g, " draw:fill=\"none\"", -1);
        return;
    }
    if (b) {  // the angle of these files goes the other way round and starts at the top
        int deg = ((lround(90 - dir) % 360) + 360) % 360, i = 0;
        while (i < w->ngrad && (w->grad[i].a != a || w->grad[i].b != b || w->grad[i].deg != deg)) i++;
        if (i == w->ngrad) {
            w->grad = realloc(w->grad, (i + 1) * sizeof(*w->grad));
            w->grad[w->ngrad++] = (typeof(*w->grad)){ a, b, deg };
            putf(&w->named,
                "<draw:gradient draw:name=\"Grad%d\" draw:style=\"linear\" draw:start-color=\"#%06x\" draw:end-color=\"#%06x\" draw:start-intensity=\"100%%\" draw:end-intensity=\"100%%\" draw:angle=\"%ddeg\" draw:border=\"0%%\"/>",
                i + 1, a & 0xFFFFFF, b & 0xFFFFFF, deg);
        }
        putf(g, " draw:fill=\"gradient\" draw:fill-gradient-name=\"Grad%d\"", i + 1);
        op = (op + seen(b)) / 2;
    } else putf(g, " draw:fill=\"solid\" draw:fill-color=\"#%06x\"", a & 0xFFFFFF);
    if (op < 100) putf(g, " draw:opacity=\"%d%%\"", op);
}

static int fill_pic(struct wr *w, const void *key, const u8 *data, size_t n, const char *ext) {  // the picture Fill<n>
    for (int i = 0; i < w->nfill; i++)
        if (w->fill[i] == key) return i + 1;
    w->fill = realloc(w->fill, (w->nfill + 1) * sizeof(*w->fill));
    w->fill[w->nfill++] = key;
    putf(&w->named,
        "<draw:fill-image draw:name=\"Fill%d\" xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>",
        w->nfill, odf_pic(&w->f, data, n, ext));
    return w->nfill;
}

static const char *const MARK[NAH] = { "", "Arrow", "Open", "Dot", "Diamond" },
                         *const DASHED[NDA] = { "", "Dashes", "Dots", "DashDot" };

static void line_out(struct str *g, const struct obj *b) {
    if (!(b->line >> 24) || b->lw <= 0) {
        put(g, " draw:stroke=\"none\"", -1);
        return;
    }
    int d = b->dash % NDA;
    putf(g, " draw:stroke=\"%s\" svg:stroke-width=\"%s\" svg:stroke-color=\"#%06x\"", d ? "dash" : "solid", len(b->lw),
        b->line & 0xFFFFFF);
    if (d) putf(g, " draw:stroke-dash=\"%s\"", DASHED[d]);
    if (seen(b->line) < 100) putf(g, " svg:stroke-opacity=\"%d%%\"", seen(b->line));
    if (b->kind != OB_LINE) return;
    float s = MAX(b->lw * 3.6f, 7);
    for (int e = 0; e < 2; e++) {
        int m = (e ? b->tail : b->head) % NAH;
        const char *n = e ? "end" : "start";
        if (m)
            putf(g, " draw:marker-%s=\"%s\" draw:marker-%s-width=\"%s\" draw:marker-%s-center=\"%s\"", n, MARK[m], n,
                len(m == AH_DIAMOND ? s * 1.2f : s), n, m >= AH_DOT ? "true" : "false");
    }
}

static void shadow_out(struct str *g, const struct obj *b) {
    if (b->shadow)
        put(g,
            " draw:shadow=\"visible\" draw:shadow-offset-x=\"0pt\" draw:shadow-offset-y=\"4pt\" draw:shadow-color=\"#000000\" draw:shadow-opacity=\"33%\" loext:shadow-blur=\"10pt\"",
            -1);
}

static void bg_out(struct wr *w, struct str *g, struct bground b) {  // attributes for a page
    if (!b.pic) {
        fill_out(w, g, b.a ? b.a | 0xFF000000 : RGB(0xFFFFFF), b.b ? b.b | 0xFF000000 : 0, b.dir);
        return;
    }
    float pw = w->d->w, ph = w->d->h, a = (float)b.pic->w / b.pic->h, q = pw / ph;
    putf(g, " draw:fill=\"bitmap\" draw:fill-image-name=\"Fill%d\"",
        fill_pic(w, b.pic->data, b.pic->data, b.pic->n, b.pic->ext));
    if (fabsf(a / q - 1) < 0.01f) put(g, " style:repeat=\"stretch\"", -1);
    else
        putf(g,
            " style:repeat=\"no-repeat\" draw:fill-image-width=\"%s\" draw:fill-image-height=\"%s\" draw:fill-image-ref-point=\"center\"",
            len(a > q ? ph * a : pw), len(a > q ? ph : pw / a));
}

// where the text lies in its box
static void box_out(struct str *g, const struct obj *b) {
    static const char *const V[] = { "top", "middle", "bottom" }, *const H[] = { "left", "center", "right", "justify" };
    putf(g,
        " fo:padding-left=\"%s\" fo:padding-top=\"%s\" fo:padding-right=\"%s\" fo:padding-bottom=\"%s\" draw:textarea-vertical-align=\"%s\" draw:textarea-horizontal-align=\"%s\" fo:wrap-option=\"%s\"",
        len(b->ml), len(b->mt), len(b->mr), len(b->mb), V[b->va % 3],
        b->nowrap && b->t ? H[b->t->p[0]->a.align & 3] : "justify", b->nowrap ? "no-wrap" : "wrap");
    if (b->fit == FIT_SHRINK)
        put(g, " draw:auto-grow-height=\"false\" draw:fit-to-size=\"shrink-to-fit\" style:shrink-to-fit=\"true\"", -1);
    else
        putf(g, " draw:auto-grow-height=\"%s\" draw:auto-grow-width=\"%s\" draw:fit-to-size=\"false\"",
            b->fit == FIT_GROW ? "true" : "false", b->nowrap && b->fit == FIT_GROW ? "true" : "false");
}

// ---- texts --------------------------------------------------------------------------------------------
static void look_out(struct wr *w, struct str *o, const struct rdoc *t, struct cattr a) {
    a.col = ink_in(t, &a);
    odf_look(&w->f, o, t, a, (struct cattr){ 0 }, true);
    if (a.fl & (C_SUPER | C_SUB)) putf(o, " style:text-position=\"%s\"", a.fl & C_SUPER ? "super 64%" : "sub 64%");
}

static void para_look(struct str *o, const struct rdoc *t, const struct pattr *a,
    const struct para *p) {  // p: whose letters they are, or NULL
    static const char *const A[] = { "start", "center", "end", "justify" };
    bool l = a->list;  // the places of lists are in the style of the list
    const char *font =
        t->font[p && p->nr ? p->r[0].a.font
                           : t->st[0].c.font];  // its lines are 100 % high there, here 1.2 times the letters
    putf(o,
        "<style:paragraph-properties fo:margin-left=\"%s\" fo:margin-right=\"%s\" fo:margin-top=\"%s\" fo:margin-bottom=\"%s\" fo:text-indent=\"%s\" fo:line-height=\"%.0f%%\" fo:text-align=\"%s\" style:tab-stop-distance=\"%s\" style:writing-mode=\"lr-tb\"",
        len(l ? 0 : a->left), len(a->right), len(a->before), len(a->after), len(l ? 0 : a->first),
        (a->line > 0 ? a->line : 1) * 120 / pb_natural(font, rd_family(font)), A[a->align & 3],
        len(t->tabs > 1 ? t->tabs : 36));
    odf_tabs(o, a);
}

static void levels_out(struct str *o, const struct rdoc *t, const struct pattr *a, color col) {  // of a list style
    float step = t->step > 0 ? t->step : RD_STEP;
    for (int l = 0; l < 10; l++) {
        struct pattr q = *a;
        q.level = l;
        bool num = a->list == LS_NUMBER;
        if (num || !a->list) {
            put(o, "<text:list-level-style-number", -1);
            if (num) odf_number(o, &q, false);
            else putf(o, " text:level=\"%d\" style:num-format=\"\"", l + 1);
            put(o, ">", 1);
        } else
            putf(o, "<text:list-level-style-bullet text:level=\"%d\" text:bullet-char=\"%s\">", l + 1, list_sign(&q));
        if (a->list)
            putf(o, "<style:list-level-properties text:space-before=\"%s\" text:min-label-width=\"%s\"/>",
                len(a->left + step * l), len(step));
        else put(o, "<style:list-level-properties/>", -1);
        putf(o, "<style:text-properties fo:color=\"#%06x\" fo:font-size=\"100%%\"/>", col & 0xFFFFFF);
        put(o, num || !a->list ? "</text:list-level-style-number>" : "</text:list-level-style-bullet>", -1);
    }
}

static const char *list_name(struct wr *w, const struct rdoc *t, const struct para *p) {
    struct str s = { 0 };
    struct cattr a = p->nr ? p->r[0].a : t->st[0].c;
    levels_out(&s, t, &p->a, t->mark ? t->mark : ink_in(t, &a));
    const char *n = odf_list(&w->f, s.b);
    free(s.b);
    return n;
}

static int page_at(const struct deck *d, const char *link) {  // of a link inside the presentation; -1
    if (*link != '#' || !isdigit((u8)link[1])) return -1;
    u32 id = strtoul(link + 1, NULL, 10);
    for (int i = 0; i < d->ns; i++)
        if (d->s[i]->uid == id) return i;
    return -1;
}

static void para_out(struct wr *w, struct str *o, const struct rdoc *t, const struct para *p) {
    struct str s = { 0 };
    para_look(&s, t, &p->a, p);
    put(&s, "<style:text-properties", -1);
    look_out(w, &s, t, p->nr ? p->r[0].a : t->st[0].c);
    put(&s, "/>", 2);
    putf(o, "<text:p text:style-name=\"%s\">", odf_style(&w->f, "P", "paragraph", NULL, s.b, NULL));
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        const struct cattr *a = &p->r[r].a;
        int n = p->r[r].n;
        if (n && !a->pic) {
            const char *u = a->link && a->link <= t->nlink ? t->link[a->link - 1] : "";
            int page = page_at(w->d, u);
            bool open = page >= 0 || (*u && *u != '#');
            s.n = 0;
            put(&s, "<style:text-properties", -1);
            look_out(w, &s, t, *a);
            put(&s, "/>", 2);
            putf(o, "<text:span text:style-name=\"%s\">", odf_style(&w->f, "T", "text", NULL, s.b, NULL));
            if (page >= 0) putf(o, "<text:a xlink:type=\"simple\" xlink:href=\"#page%d\">", page + 1);
            else if (open) {
                put(o, "<text:a xlink:type=\"simple\" xlink:href=\"", -1);
                xsafe(o, u, -1);
                put(o, "\">", 2);
            }
            if (open) {  // only plain characters may stand in it
                for (int i = at; i < at + n; i++)
                    if ((u8)p->s[i] < ' ') p->s[i] == '\v' || p->s[i] == '\t' ? put(o, " ", 1) : (void)0;
                    else xsafe(o, p->s + i, 1);
                put(o, "</text:a>", -1);
            } else odf_span(o, p->s + at, n);
            put(o, "</text:span>", -1);
        }
        at += n;
    }
    put(o, "</text:p>", -1);
    free(s.b);
}

static void flow_out(struct wr *w, struct str *o, const struct rdoc *t, int i, int end) {
    char open[10][24];
    int no = 0;
    for (; i < end; i++) {
        const struct para *p = t->p[i];
        int lv = p->a.list ? MIN(p->a.level + 1, 9) : 0;
        char want[24] = "";
        if (lv) snprintf(want, sizeof(want), "%s", list_name(w, t, p));
        while (no > lv || (no == lv && no && (strcmp(open[no - 1], want) || p->a.start))) {
            put(o, "</text:list-item></text:list>", -1);
            no--;
        }
        if (lv) {
            if (no == lv) put(o, "</text:list-item>", -1);
            bool fresh = no < lv;
            while (no < lv) {
                strcpy(open[no], want);
                putf(o, "<text:list text:style-name=\"%s\">", want);
                if (++no < lv) put(o, "<text:list-item>", -1);
            }
            if (p->a.list == LS_NUMBER && ((fresh && p->num > 1) || p->a.start))
                putf(o, "<text:list-item text:start-value=\"%d\">", MAX(1, p->num));
            else put(o, "<text:list-item>", -1);
        }
        para_out(w, o, t, p);
    }
    while (no--) put(o, "</text:list-item></text:list>", -1);
}

static void text_out(struct wr *w, struct str *o, struct obj *b) {
    if (!b->t || (b->t->np == 1 && !b->t->p[0]->n && b->role)) return;
    rd_number(b->t);
    flow_out(w, o, b->t, 0, b->t->np);
}

// ---- objects ------------------------------------------------------------------------------------------
#define MM 35.27778f  // 1/100 mm in a point

// Shapes with an outline of their own are turned first and mirrored then: a mirrored one says the other angle.
static float turn_of(const struct obj *b, float rot) { return b->mx != b->my ? -rot : rot; }

static void at_out(struct str *o, const struct obj *b, float rot) {
    putf(o, " svg:width=\"%s\" svg:height=\"%s\"", len(b->w), len(b->h));
    rot = fmodf(rot, 360);
    if (fabsf(rot) < 0.01f) {
        putf(o, " svg:x=\"%s\" svg:y=\"%s\"", len(b->x), len(b->y));
        return;
    }
    double r = rot * M_PI / 180, c = cos(r), s = sin(r), cx = b->x + b->w / 2,
           cy = b->y + b->h / 2;  // around the corner
    putf(o, " draw:transform=\"rotate (%.6f) translate (%s %s)\"", -r, len(cx - b->w / 2 * c + b->h / 2 * s),
        len(cy - b->w / 2 * s - b->h / 2 * c));
}

static void alt_out(struct str *o, const struct obj *b) {
    if (!*b->alt) return;
    put(o, "<svg:desc>", -1);
    xsafe(o, b->alt, -1);
    put(o, "</svg:desc>", -1);
}

static void click_out(struct wr *w, struct str *o, const struct obj *b) {  // what a click does in the show
    static const char *const J[][2] = { { "#next", "next-page" }, { "#prev", "previous-page" },
        { "#first", "first-page" }, { "#last", "last-page" } };
    const char *u = b->link, *act = "show";
    struct str h = { 0 };
    for (int i = 0; i < 4; i++)
        if (!strcmp(u, J[i][0])) act = J[i][1];
    int page = page_at(w->d, u);
    if (page >= 0) putf(&h, "#page%d", page + 1);
    else if (*u && *u != '#') xsafe(&h, u, -1);
    if (h.n || strcmp(act, "show")) {
        putf(o,
            "<office:event-listeners><presentation:event-listener script:event-name=\"dom:click\" presentation:action=\"%s\"",
            act);
        if (h.n)
            putf(o, " xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onRequest\"", h.b);
        put(o, "/></office:event-listeners>", -1);
    }
    free(h.b);
}

// Layouts are master pages. The type of a layout is a part of the name, so that it can be read again.
static const char *master_name(const struct wr *w, const struct layout *l) {
    static char b[48];
    char t[16];
    int n = 0;
    for (const char *c = *l->type ? l->type : "cust"; *c && n < 15; c++)
        if (isalnum((u8)*c)) t[n++] = *c;
    t[n] = 0;
    snprintf(b, sizeof(b), "Vectra_%s_%d", t, (int)(l - w->d->dz->l) + 1);
    return b;
}

// the start tag without its place and its end; cls: which place it is, NULL: none; frees g
static void open_out(
    struct wr *w, struct str *o, const char *tag, const struct obj *b, struct str *g, const char *cls) {
    char par[80];
    if (cls)
        snprintf(par, sizeof(par), "%s-%s", master_name(w, w->l),
            !strcmp(cls, "outline")                                                          ? "outline1"
                : !strcmp(cls, "title") || !strcmp(cls, "subtitle") || !strcmp(cls, "notes") ? cls
                                                                                             : "backgroundobjects");
    struct str s = { 0 };
    putf(&s, "<style:graphic-properties%s/>", g->b ? g->b : "");
    const char *st =
        odf_style(&w->f, cls ? "pr" : "gr", cls ? "presentation" : "graphic", cls ? par : "standard", s.b, NULL);
    free(s.b);
    putf(o, "<draw:%s", tag);
    if (*b->name) {
        put(o, " draw:name=\"", -1);
        xsafe(o, b->name, -1);
        put(o, "\"", 1);
    }
    putf(o, " %s:style-name=\"%s\" draw:layer=\"%s\"", cls ? "presentation" : "draw", st,
        w->f.in_master ? "backgroundobjects" : "layout");
    if (cls) putf(o, " presentation:class=\"%s\"", cls);
    free(g->b);
    *g = (struct str){ 0 };
}

static void table_out(struct wr *w, struct str *o, struct obj *b) {
    struct rdoc *t = b->t;
    rd_layout(t);
    struct rtable *g = &t->tb[0];
    color grid = rd_grid(t, g);
    putf(o, "<table:table%s>", t->p[0]->a.head ? " table:use-first-row-styles=\"true\"" : "");
    for (int i = 0; i < g->ncol; i++)
        putf(o, "<table:table-column table:style-name=\"%s\"/>",
            odf_style(&w->f, "co", "table-column", NULL,
                sfmt(
                    "<style:table-column-properties style:column-width=\"%s\" style:use-optimal-column-width=\"false\"/>",
                    len(g->w[i])),
                NULL));
    for (int k = 0; k < t->ncell;) {
        int row = t->cell[k].row, c = 0;
        putf(o, "<table:table-row table:style-name=\"%s\">",
            odf_style(&w->f, "ro", "table-row", NULL,
                sfmt("<style:table-row-properties style:row-height=\"%s\" style:use-optimal-row-height=\"false\"/>",
                    len(t->cell[k].r.h)),
                NULL));
        for (; k < t->ncell && t->cell[k].row == row; k++) {
            struct rcell *q = &t->cell[k];
            if (q->col < c) continue;
            for (; c < q->col && c < g->ncol; c++) put(o, "<table:table-cell/>", -1);
            int span = CLAMP(q->span, 1, g->ncol - c), down = 1;
            for (int m = k + 1; m < t->ncell && !q->vjoin; m++)
                if (t->cell[m].col == q->col) {
                    if (!t->cell[m].vjoin || t->cell[m].row != row + down) break;
                    down++;
                }
            if (q->vjoin) {
                for (int m = 0; m < span; m++) put(o, "<table:covered-table-cell/>", -1);
                c += span;
                continue;
            }
            struct str s = { 0 }, f = { 0 };
            fill_out(w, &f, q->shade, 0, 0);
            const char *pad = len(g->pad), *side = len(g->side),
                       *line = g->lines ? sfmt("0.75pt solid #%06x", grid & 0xFFFFFF) : "none",
                       *va = t->p[q->p0]->a.va == VC_BOTTOM ? "bottom"
                : t->p[q->p0]->a.va == VC_MIDDLE || !g->top ? "middle"
                                                            : "top";
            putf(&s,
                "<loext:graphic-properties%s draw:textarea-vertical-align=\"%s\" fo:padding-top=\"%s\" fo:padding-bottom=\"%s\" fo:padding-left=\"%s\" fo:padding-right=\"%s\"/>",
                f.b, va, pad, pad, side, side);
            putf(&s, "<style:table-cell-properties style:vertical-align=\"%s\" fo:border=\"%s\"", va, line);
            if (q->shade) putf(&s, " fo:background-color=\"#%06x\"", q->shade & 0xFFFFFF);
            putf(&s, "/><style:paragraph-properties fo:border=\"%s\"/>", line);
            putf(o, "<table:table-cell table:style-name=\"%s\"", odf_style(&w->f, "ce", "table-cell", NULL, s.b, NULL));
            free(s.b);
            free(f.b);
            if (span > 1) putf(o, " table:number-columns-spanned=\"%d\"", span);
            if (down > 1) putf(o, " table:number-rows-spanned=\"%d\"", down);
            put(o, ">", 1);
            flow_out(w, o, t, q->p0, q->p1);
            put(o, "</table:table-cell>", -1);
            for (int m = 1; m < span; m++) put(o, "<table:covered-table-cell/>", -1);
            c += span;
        }
        for (; c < g->ncol; c++) put(o, "<table:table-cell/>", -1);
        put(o, "</table:table-row>", -1);
    }
    put(o, "</table:table>", -1);
}

static void ops_out(struct str *o, const struct gpath *g, float w, float h) {  // an outline in a box of this size
    const float *q = g->xy;
    char was = 0;
    for (int i = 0; i < g->n; i++) {
        char k = g->op[i];
        int n = k == 'C' ? 6 : k == 'Z' ? 0 : 2;
        if (k != was || k == 'M' || k == 'Z') putf(o, " %c", k);
        was = k;
        for (int j = 0; j < n; j++) putf(o, " %ld", lround(q[j] * (j & 1 ? h : w)));
        q += n;
    }
}

// The outline of a shape, in 1/100 mm: LibreOffice scales the outline to the shape, but not always the place of the
// text. Cylinders, cubes and notes have parts that are lighter or darker, which only the second attribute can say
// (letters I and K); it has to come after the first one.
static void geometry_out(struct str *o, const struct obj *b) {
    struct gpath *g = shape_outline(b);
    struct rect in = shape_inner(b);
    float w = MAX(b->w, 0.1f), h = MAX(b->h, 0.1f), ss = MIN(w, h), a = b->adj[0], U = MAX(1, roundf(w * MM)),
          V = MAX(1, roundf(h * MM));
    long l = lround(in.x * MM), t = lround(in.y * MM), r = lround((in.x + in.w) * MM), e = lround((in.y + in.h) * MM);
    int n = shape_adjs(b->shape);
    putf(o, "<draw:enhanced-geometry%s svg:viewBox=\"0 0 %.0f %.0f\" draw:text-areas=\"%ld %ld %ld %ld\"",
        b->mx != b->my ? " draw:mirror-horizontal=\"true\"" : "", U, V, l, t, r, e);
    if (b->shape < SH_PATH && !*b->preset) {
        putf(o, " draw:type=\"ooxml-%s\"", SHAPES[b->shape].preset);
        if (n) put(o, " draw:modifiers=\"", -1);
        for (int i = 0; i < n; i++)
            putf(o, "%s%ld", i ? " " : "", lround(b->adj[i] * (shape_angle(b->shape, i) ? 60000 : 100000)));
        if (n) put(o, "\"", 1);
    } else put(o, " draw:type=\"non-primitive\"", -1);
    struct str p = { 0 }, x = { 0 };
    ops_out(&p, g, U, V);
    path_free(g);
#define X(v_) lround((v_) * U)
#define Y(v_) lround((v_) * V)
    if (b->shape == SH_CUBE) {
        float q = clampf(a, 0, 1) * ss, u = q / w, v = q / h;
        put(&x, p.b, p.n);
        putf(&x, " S N M 0 %ld L %ld 0 %ld 0 %ld %ld Z K S N M %ld %ld L %ld 0 %ld %ld %ld %ld Z I S N", Y(v), X(u),
            X(1), X(1 - u), Y(v), X(1 - u), Y(v), X(1), X(1), Y(1 - v), X(1 - u), Y(1));
        put(&x, p.b, p.n);
        putf(&x, " F N M 0 %ld L %ld %ld %ld 0 F N M %ld %ld L %ld %ld F N", Y(v), X(1 - u), Y(v), X(1), X(1 - u), Y(v),
            X(1 - u), Y(1));
    } else if (b->shape == SH_CAN) {
        float q = clampf(a, 0, 0.5f * h / ss) * ss / 2 / h, k = 0.2761f;  // half of the ellipse on top
        char top[200];
        snprintf(top, sizeof(top),
            " M 0 %ld C 0 %ld %ld 0 %ld 0 %ld 0 %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld 0 %ld 0 %ld", Y(q),
            Y(q * (1 - 2 * k)), X(0.5f - k), X(0.5f), X(0.5f + k), X(1), Y(q * (1 - 2 * k)), X(1), Y(q), X(1),
            Y(q * (1 + 2 * k)), X(0.5f + k), Y(q * 2), X(0.5f), Y(q * 2), X(0.5f - k), Y(q * 2), Y(q * (1 + 2 * k)),
            Y(q));
        put(&x, p.b, p.n);
        putf(&x, " S N%s Z K S N%s F N%s Z F N", top, p.b, top);
    } else if (b->shape == SH_FOLD) {
        float q = clampf(a, 0, 0.5f) * ss, u = q / w, v = q / h;
        char fold[120];
        snprintf(fold, sizeof(fold), " M %ld %ld L %ld %ld %ld %ld Z", X(1 - u), Y(1), X(1 - 0.8f * u), Y(1 - 0.8f * v),
            X(1), Y(1 - v));
        put(&x, p.b, p.n);
        putf(&x, " S N%s I S N%s F N%s F N", fold, p.b, fold);
    }
#undef X
#undef Y
    if (!x.n) put(&p, " N", 2);
    if (x.n) {
        put(o, " draw:enhanced-path=\"", -1);
        for (const char *c = x.b + 1; *c; c++)  // without the letters that not everybody knows
            if ((*c == 'I' || *c == 'K') && c[1] == ' ') c++;
            else put(o, c, 1);
        putf(o, "\" drawooo:enhanced-path=\"%s\"", x.b + 1);
    } else putf(o, " draw:enhanced-path=\"%s\"", p.b + 1);
    put(o, "/>", 2);
    free(p.b);
    free(x.b);
}

static float inch(const u8 *b, size_t n, bool png) {  // dots per inch that a picture asks for
    if (png)
        for (size_t i = 8; i + 20 < n; i += 12 + (size_t)(b[i] << 24 | b[i + 1] << 16 | b[i + 2] << 8 | b[i + 3])) {
            if (!memcmp(b + i + 4, "IDAT", 4)) break;
            if (!memcmp(b + i + 4, "pHYs", 4) && b[i + 16] == 1)
                return (b[i + 8] << 24 | b[i + 9] << 16 | b[i + 10] << 8 | b[i + 11]) * 0.0254f;
        }
    else if (n > 20 && b[0] == 0xFF && b[1] == 0xD8 && b[3] == 0xE0 && !memcmp(b + 6, "JFIF", 4) && b[13])
        return (b[14] << 8 | b[15]) * (b[13] == 2 ? 2.54f : 1);
    return 0;
}

float pic_inch(const struct pict *p) {
    float d = inch(p->data, p->n, p->n > 8 && p->data[0] == 0x89);
    return d > 1 ? d : 96;
}

static void pic_out(struct wr *w, struct str *o, struct obj *b, float rot, const char *cls) {
    struct str g = { 0 };
    const struct pict *p = b->pic;
    bool crop = false, form = b->shape == SH_ROUND || b->shape == SH_ELLIPSE;
    for (int i = 0; i < 4; i++) crop |= b->crop[i] > 0.0005f;
    struct obj f = *b;
    f.kind = OB_BOX;
    line_out(&g, &f);
    shadow_out(&g, b);
    if (form) {  // a shape that is filled with the picture
        int fill;
        if (crop) {
            int W, H;
            struct image *m = image_decode_most(p->data, p->n, 4e6f, &W, &H), *q = NULL;
            if (m) {
                int x0 = clampf(b->crop[0], 0, 0.98f) * m->w, y0 = clampf(b->crop[1], 0, 0.98f) * m->h,
                    x1 = MAX(x0 + 1, m->w - (int)(clampf(b->crop[2], 0, 0.98f) * m->w)),
                    y1 = MAX(y0 + 1, m->h - (int)(clampf(b->crop[3], 0, 0.98f) * m->h));
                x1 = MIN(x1, m->w), y1 = MIN(y1, m->h);
                q = image_new(x1 - x0, y1 - y0);
                for (int y = 0; q && y < q->h; y++)
                    memcpy(q->px + (size_t)y * q->w, m->px + (size_t)(y + y0) * m->w + x0, q->w * 4);
                image_free(m);
            }
            size_t n = 0;
            u8 *c = q ? png_of(q, &n) : NULL;
            fill = c ? fill_pic(w, b, c, n, "png") : fill_pic(w, p->data, p->data, p->n, p->ext);
            free(c);
        } else fill = fill_pic(w, p->data, p->data, p->n, p->ext);
        putf(&g, " draw:fill=\"bitmap\" draw:fill-image-name=\"Fill%d\" style:repeat=\"stretch\"", fill);
        if (b->op < 0.999f) putf(&g, " draw:opacity=\"%ld%%\"", lround(b->op * 100));
        open_out(w, o, "custom-shape", b, &g, NULL);
        at_out(o, b, turn_of(b, rot));
        put(o, ">", 1);
        alt_out(o, b);
        click_out(w, o, b);
        put(o, "<text:p/>", -1);
        geometry_out(o, b);
        put(o, "</draw:custom-shape>", -1);
        return;
    }
    if (!b->fill) put(&g, " draw:fill=\"none\"", -1);
    if (b->mx != b->my) put(&g, " style:mirror=\"horizontal\"", -1);
    if (b->op < 0.999f) putf(&g, " draw:image-opacity=\"%ld%%\"", lround(b->op * 100));
    if (crop) {  // in lengths of the picture as large as it wants to be
        float k = 72 / pic_inch(p);
        putf(&g, " fo:clip=\"rect(%s, %s, %s, %s)\"", len(b->crop[1] * p->h * k), len(b->crop[2] * p->w * k),
            len(b->crop[3] * p->h * k), len(b->crop[0] * p->w * k));
    }
    open_out(w, o, "frame", b, &g, cls);
    at_out(o, b, rot);
    putf(o, "><draw:image xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>",
        odf_pic(&w->f, p->data, p->n, p->ext));
    click_out(w, o, b);
    alt_out(o, b);
    put(o, "</draw:frame>", -1);
}

static void wire_out(struct wr *w, struct str *o, const struct obj *b) {  // lines, also with two corners or as a curve
    struct str g = { 0 };
    float p[4];
    line_ends(b, p);
    line_out(&g, b);
    shadow_out(&g, b);
    put(&g, " draw:fill=\"none\"", -1);
    open_out(w, o, b->shape == LN_LINE ? "line" : "connector", b, &g, NULL);
    if (b->shape != LN_LINE) {  // the way as it is, in 1/100 mm
        long x0 = lround(p[0] * MM), y0 = lround(p[1] * MM), x1 = lround(p[2] * MM), y1 = lround(p[3] * MM),
             m = (x0 + x1) / 2;
        putf(o, " draw:type=\"%s\"", b->shape == LN_ELBOW ? "standard" : "curve");
        if (b->shape == LN_ELBOW) putf(o, " svg:d=\"M%ld %ldH%ldV%ldH%ld\"", x0, y0, m, y1, x1);
        else putf(o, " svg:d=\"M%ld %ldC%ld %ld %ld %ld %ld %ld\"", x0, y0, m, y0, m, y1, x1, y1);
        putf(o, " svg:viewBox=\"0 0 %ld %ld\"", labs(x1 - x0) + 1, labs(y1 - y0) + 1);
    }
    putf(o, " svg:x1=\"%s\" svg:y1=\"%s\" svg:x2=\"%s\" svg:y2=\"%s\">", len(p[0]), len(p[1]), len(p[2]), len(p[3]));
    alt_out(o, b);
    click_out(w, o, b);
    put(o, b->shape == LN_LINE ? "</draw:line>" : "</draw:connector>", -1);
}

static const struct obj *place_of(const struct layout *l, const struct obj *b) {
    for (int i = 0; b->role && l && i < l->n; i++)
        if (l->o[i]->role == b->role && l->o[i]->idx == b->idx) return l->o[i];
    return NULL;
}

static void obj_out(struct wr *w, struct str *o, struct slide *s, struct obj *b, bool group) {
    static const char *const C[] = { NULL, "title", "subtitle", "outline", "graphic", NULL, NULL };
    const char *cls = group || w->f.in_master ? NULL : C[b->role < LEN(C) ? b->role : 0];
    struct str g = { 0 };
    // a shape that stands on its head is one that is turned by 180 degrees and mirrored; its text turns with it
    float rot = b->rot + (b->my && b->kind != OB_LINE ? 180 : 0);
    if (b->kind == OB_LINE) {
        wire_out(w, o, b);
        return;
    }
    if (b->pic) {
        pic_out(w, o, b, rot, cls && b->role == RO_PIC ? cls : NULL);
        return;
    }
    if (b->kind == OB_TABLE || (b->kind == OB_CHART && b->ch)) {
        shadow_out(&g, b);
        put(&g, " draw:stroke=\"none\" draw:fill=\"none\"", -1);
        open_out(w, o, "frame", b, &g, cls ? b->kind == OB_TABLE ? "table" : "chart" : NULL);
        struct obj f = *b;
        if (b->kind == OB_TABLE) rd_layout(b->t), f.h = MAX(f.h, b->t->height);
        at_out(o, &f, 0);
        put(o, ">", 1);
        if (b->kind == OB_TABLE) table_out(w, o, b);
        else {
            struct chart k = *b->ch;
            k.w = b->w, k.h = b->h;
            putf(o,
                "<draw:object xlink:href=\"./Object %d\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>",
                ++w->nobj);
            odf_chart_out(&w->f, b->bk, &k, w->nobj, k.ink ? k.ink : ink_of(w->d, s));
        }
        click_out(w, o, b);
        alt_out(o, b);
        put(o, "</draw:frame>", -1);
        return;
    }
    if (b->kind != OB_BOX) return;
    const struct obj *q = place_of(w->l, b);
    bool frame = b->shape == SH_RECT && !b->fill2;  // a box with text, else a shape
    fill_out(w, &g, b->fill, b->fill2, b->gdir + rot);
    line_out(&g, b);
    shadow_out(&g, b);
    box_out(&g, b);
    if (frame) {
        open_out(w, o, "frame", b, &g, cls);
        if (cls && (!q || b->own || b->x != q->x || b->y != q->y || b->w != q->w || b->h != q->h))
            put(o, " presentation:user-transformed=\"true\"", -1);
        if (cls && obj_empty(b)) put(o, " presentation:placeholder=\"true\"", -1);
        at_out(o, b, rot);
        put(o, "><draw:text-box>", -1);
        text_out(w, o, b);
        put(o, "</draw:text-box>", -1);
        click_out(w, o, b);
        alt_out(o, b);
        put(o, "</draw:frame>", -1);
        return;
    }
    open_out(w, o, "custom-shape", b, &g, NULL);
    at_out(o, b, turn_of(b, rot));
    put(o, ">", 1);
    alt_out(o, b);
    click_out(w, o, b);
    int was = o->n;
    text_out(w, o, b);
    if (o->n == was) put(o, "<text:p/>", -1);
    geometry_out(o, b);
    put(o, "</draw:custom-shape>", -1);
}

static void objects_out(struct wr *w, struct str *o, struct slide *s) {
    for (int i = 0; i < s->n;) {
        struct obj *b = s->o[i];
        int e = i + 1;
        while (b->grp && e < s->n && s->o[e]->grp == b->grp) e++;
        bool group = b->grp && e > i + 1;
        if (group)
            putf(o, "<draw:g draw:style-name=\"%s\" draw:layer=\"%s\">",
                odf_style(&w->f, "gr", "graphic", NULL, "", NULL), w->f.in_master ? "backgroundobjects" : "layout");
        for (; i < e; i++) obj_out(w, o, s, s->o[i], group);
        if (group) put(o, "</draw:g>", -1);
    }
}

// ---- pages --------------------------------------------------------------------------------------------
// what the texts of a place look like, for new texts in other programs
static void place_style(struct wr *w, struct str *o, const char *master, const char *show, const char *what,
    const struct obj *b, int level) {
    const struct rdoc *t = b->t;
    putf(o, "<style:style style:name=\"%s-%s", master, what);
    if (level) putf(o, "%d", level);
    put(o, "\" style:display-name=\"", -1);
    xsafe(o, show, -1);
    putf(o, "-%s", what);
    if (level) putf(o, "%d", level);
    put(o, "\" style:family=\"presentation\"", -1);
    if (level > 1) putf(o, " style:parent-style-name=\"%s-%s%d\"", master, what, level - 1);
    put(o, "><style:graphic-properties", -1);
    struct pattr a = t->st[0].p;
    struct cattr c = t->st[0].c;
    a.level = MAX(level - 1, 0);
    c.size = box_size(t, a.level);
    if (level <= 1) {
        put(o, " draw:stroke=\"none\" draw:fill=\"none\"", -1);
        box_out(o, b);
        putf(o, "><text:list-style style:name=\"%s-%s%s\">", master, what, level ? "1" : "");
        levels_out(o, t, &a, t->mark ? t->mark : ink_in(t, &c));
        put(o, "</text:list-style></style:graphic-properties>", -1);
    } else put(o, "/>", 2);
    para_look(o, t, &a, NULL);
    put(o, "<style:text-properties", -1);
    look_out(w, o, t, c);
    put(o, "/></style:style>", -1);
}

static void master_out(struct wr *w, struct str *styles, struct str *o, int k, struct obj *const *role) {
    struct design *z = w->d->dz;
    struct layout *l = &z->l[k];
    char name[48], show[60];
    snprintf(name, sizeof(name), "%s", master_name(w, l));
    snprintf(show, sizeof(show), "%s", *l->name ? l->name : name);
    for (int i = 0; i < k; i++)
        if (!strcmp(z->l[i].name, l->name)) snprintf(show, sizeof(show), "%s %d", l->name, k + 1);
    struct obj *use[7];
    memcpy(use, role, sizeof(use));
    for (int i = l->n - 1; i >= 0; i--)
        if (l->o[i]->role && l->o[i]->t) use[l->o[i]->role] = l->o[i];
    place_style(w, styles, name, show, "title", use[RO_TITLE], 0);
    place_style(w, styles, name, show, "subtitle", use[RO_SUB] ? use[RO_SUB] : use[RO_TITLE], 0);
    for (int i = 1; i < 10; i++) place_style(w, styles, name, show, "outline", use[RO_BODY], i);
    putf(styles, "<style:style style:name=\"%s-notes\" style:display-name=\"", name);
    xsafe(styles, show, -1);
    put(styles,
        "-notes\" style:family=\"presentation\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties fo:font-size=\"13pt\"/></style:style>",
        -1);
    for (int i = 0; i < 2; i++) {
        putf(styles, "<style:style style:name=\"%s-%s\" style:display-name=\"", name,
            i ? "background" : "backgroundobjects");
        xsafe(styles, show, -1);
        putf(styles, "-%s\" style:family=\"presentation\"><style:graphic-properties",
            i ? "background" : "backgroundobjects");
        if (i) {
            put(styles, " draw:stroke=\"none\"", -1);
            bg_out(w, styles, l->bg);
        }
        put(styles, "/></style:style>", -1);
    }
    struct str g = { 0 };
    bg_out(w, &g, l->bg);
    putf(o, "<style:master-page style:name=\"%s\" style:display-name=\"", name);
    xsafe(o, show, -1);
    putf(o, "\" style:page-layout-name=\"PM1\" draw:style-name=\"%s\"><loext:theme loext:name=\"",
        odf_style(&w->f, "Mdp", "drawing-page", NULL,
            sfmt("<style:drawing-page-properties draw:background-size=\"border\"%s/>", g.b), NULL));
    free(g.b);
    g = (struct str){ 0 };
    static const char *const N[] = { "dark1", "light1", "dark2", "light2", "accent1", "accent2", "accent3", "accent4",
        "accent5", "accent6", "hyperlink", "followed-hyperlink" };
    color c[12] = { z->ink, z->bg, z->ink2, z->bg2, z->ac[0], z->ac[1], z->ac[2], z->ac[3], z->ac[4], z->ac[5], z->link,
        z->link };
    xsafe(o, z->name, -1);
    put(o, "\"><loext:theme-colors loext:name=\"", -1);
    xsafe(o, z->name, -1);
    put(o, "\">", 2);
    for (int i = 0; i < 12; i++)
        putf(o, "<loext:color loext:name=\"%s\" loext:color=\"#%06x\"/>", N[i], c[i] & 0xFFFFFF);
    put(o, "</loext:theme-colors></loext:theme>", -1);
    struct slide fake = { .lay = k };
    w->l = l;
    for (int i = 0; i < l->n; i++)
        if (!l->o[i]->role) obj_out(w, o, &fake, l->o[i], false);
    static const char *const C[] = { "", "title", "subtitle", "outline", "graphic", "page-number", "footer" };
    for (int i = 0; i < l->n; i++) {
        struct obj *b = l->o[i];
        if (!b->role || b->role >= LEN(C) || !b->t) continue;
        line_out(&g, b);
        fill_out(w, &g, b->fill, b->fill2, b->gdir + b->rot);
        box_out(&g, b);
        open_out(w, o, "frame", b, &g, C[b->role]);
        if (b->role < RO_NUM) put(o, " presentation:placeholder=\"true\"", -1);
        at_out(o, b, b->rot);
        put(o, "><draw:text-box>", -1);
        if (b->role >= RO_NUM) {
            struct str s = { 0 };
            para_look(&s, b->t, &b->t->st[0].p, NULL);
            put(&s, "<style:text-properties", -1);
            look_out(w, &s, b->t, b->t->st[0].c);
            put(&s, "/>", 2);
            putf(o, "<text:p text:style-name=\"%s\">%s</text:p>", odf_style(&w->f, "P", "paragraph", NULL, s.b, NULL),
                b->role == RO_NUM ? "<text:page-number>&lt;number&gt;</text:page-number>" : "<presentation:footer/>");
            free(s.b);
        }
        put(o, "</draw:text-box></draw:frame>", -1);
    }
    w->l = NULL;
    putf(o,
        "<presentation:notes style:page-layout-name=\"PM0\"><draw:page-thumbnail draw:layer=\"backgroundobjects\" svg:width=\"420pt\" svg:height=\"%s\" svg:x=\"87.6pt\" svg:y=\"70pt\" presentation:class=\"page\"/><draw:frame presentation:style-name=\"%s-notes\" draw:layer=\"backgroundobjects\" svg:width=\"420pt\" svg:height=\"400pt\" svg:x=\"87.6pt\" svg:y=\"390pt\" presentation:class=\"notes\" presentation:placeholder=\"true\"><draw:text-box/></draw:frame></presentation:notes></style:master-page>",
        len(420 * w->d->h / w->d->w), name);
}

static bool has_notes(const struct slide *s) { return s->notes && (s->notes->np > 1 || s->notes->p[0]->n); }

static void page_out(struct wr *w, struct str *o, int k) {
    static const char *const T[NTR] = { "", "smil:type=\"fade\" smil:subtype=\"crossfade\"",
        "smil:type=\"pushWipe\" smil:subtype=\"fromRight\"",
        "smil:type=\"barWipe\" smil:subtype=\"leftToRight\" smil:direction=\"reverse\"", "smil:type=\"zoom\"" };
    struct deck *d = w->d;
    struct slide *s = d->s[k];
    const struct layout *l = w->l = lay_of(d, s);
    bool big = !strcmp(l->type, "title"), num = false, foot = false;
    for (int i = 0; i < l->n && !big; i++)
        num |= l->o[i]->role == RO_NUM && d->numbers, foot |= l->o[i]->role == RO_FOOT && *d->foot;
    struct str g = { 0 };
    putf(&g,
        "<style:drawing-page-properties presentation:background-visible=\"true\" presentation:background-objects-visible=\"true\" presentation:display-footer=\"%s\" presentation:display-page-number=\"%s\" presentation:display-date-time=\"false\"",
        foot ? "true" : "false", num ? "true" : "false");
    if (s->trans)
        putf(&g, " presentation:transition-speed=\"%s\" %s",
            s->tsec > 0.8f        ? "slow"
                : s->tsec > 0.35f ? "medium"
                                  : "fast",
            T[s->trans % NTR]);
    if (s->stay > 0) putf(&g, " presentation:transition-type=\"automatic\" presentation:duration=\"PT%gS\"", s->stay);
    if (s->hidden) put(&g, " presentation:visibility=\"hidden\"", -1);
    if (s->own_bg) {
        put(&g, " draw:background-size=\"border\"", -1);
        bg_out(w, &g, s->bg);
    }
    put(&g, "/>", 2);
    putf(o, "<draw:page draw:name=\"page%d\" draw:style-name=\"%s\" draw:master-page-name=\"%s\"%s>", k + 1,
        odf_style(&w->f, "dp", "drawing-page", NULL, g.b, NULL), master_name(w, l),
        foot ? " presentation:use-footer-name=\"ftr1\"" : "");
    free(g.b);
    objects_out(w, o, s);
    put(o, "<presentation:notes>", -1);
    putf(o,
        "<draw:page-thumbnail draw:layer=\"layout\" svg:width=\"420pt\" svg:height=\"%s\" svg:x=\"87.6pt\" svg:y=\"70pt\" draw:page-number=\"%d\" presentation:class=\"page\"/>",
        len(420 * d->h / d->w), k + 1);
    putf(o,
        "<draw:frame presentation:style-name=\"%s-notes\" draw:layer=\"layout\" svg:width=\"420pt\" svg:height=\"400pt\" svg:x=\"87.6pt\" svg:y=\"390pt\" presentation:class=\"notes\"%s><draw:text-box>",
        master_name(w, l), has_notes(s) ? "" : " presentation:placeholder=\"true\"");
    if (has_notes(s)) {
        rd_number(s->notes);
        flow_out(w, o, s->notes, 0, s->notes->np);
    }
    put(o, "</draw:text-box></draw:frame></presentation:notes></draw:page>", -1);
}

int odp_save(struct deck *d, const char *path) {
    struct wr *w = calloc(1, sizeof(*w));
    struct str s = { 0 }, styles = { 0 }, masters = { 0 };
    w->d = d;
    odf_open(&w->f, "application/vnd.oasis.opendocument.presentation");
    put(&w->named, "", 0);
    // the places of a design for the layouts that do not have them
    struct design *z = d->dz, *own = NULL;
    struct obj *role[7] = { 0 };
    for (int k = 0; k < z->nl; k++)
        for (int i = 0; i < z->l[k].n; i++) {
            struct obj *b = z->l[k].o[i];
            if (b->role && b->role < 7 && b->t && (!role[b->role] || !strcmp(z->l[k].type, "obj"))) role[b->role] = b;
        }
    if (!role[RO_TITLE] || !role[RO_BODY]) {
        own = design_new(0, d->w, d->h);
        for (int i = 0; i < own->l[1].n; i++) {
            struct obj *b = own->l[1].o[i];
            if (b->role && b->t && !role[b->role]) role[b->role] = b;
        }
    }
    w->f.in_master = true;
    for (int k = 0; k < z->nl; k++) master_out(w, &styles, &masters, k, role);
    design_free(own);
    w->f.in_master = false;
    struct str *o = &w->f.body;
    if (*d->foot) {
        put(o, "<presentation:footer-decl presentation:name=\"ftr1\">", -1);
        xsafe(o, d->foot, -1);
        put(o, "</presentation:footer-decl>", -1);
    }
    for (int k = 0; k < d->ns; k++) page_out(w, o, k);
    odf_head(&s, "document-content");
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls><office:automatic-styles>", w->f.fonts.b);
    put(&s, w->f.sty.b, w->f.sty.n);
    put(&s, "</office:automatic-styles><office:body><office:presentation>", -1);
    put(&s, o->b, o->n);
    free(o->b);
    *o = (struct str){ 0 };
    put(&s, "</office:presentation></office:body></office:document-content>", -1);
    odf_xml(&w->f, "content.xml", &s);
    odf_head(&s, "document-styles");
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls><office:styles>", w->f.fonts.b);
    put(&s, w->named.b, w->named.n);
    static const char *const M[][2] = { { "Arrow", "M10 0l10 20h-20z" },
        { "Open", "M10 0l10 18-3.2 2-6.8-12.5-6.8 12.5-3.2-2z" },
        { "Dot", "M10 0c5.52 0 10 4.48 10 10s-4.48 10-10 10-10-4.48-10-10 4.48-10 10-10z" },
        { "Diamond", "M10 0l10 10-10 10-10-10z" } };
    for (int i = 0; i < 4; i++)
        putf(&s, "<draw:marker draw:name=\"%s\" svg:viewBox=\"0 0 20 20\" svg:d=\"%s\"/>", M[i][0], M[i][1]);
    put(&s,
        "<draw:stroke-dash draw:name=\"Dashes\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:distance=\"300%\"/>"
        "<draw:stroke-dash draw:name=\"Dots\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"120%\" draw:distance=\"140%\"/>"
        "<draw:stroke-dash draw:name=\"DashDot\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:dots2=\"1\" draw:dots2-length=\"100%\" draw:distance=\"300%\"/>"
        "<style:default-style style:family=\"graphic\"><style:graphic-properties fo:wrap-option=\"wrap\"/><style:paragraph-properties style:writing-mode=\"lr-tb\"/><style:text-properties fo:font-size=\"18pt\" fo:language=\"en\" fo:country=\"US\"/></style:default-style>"
        "<style:style style:name=\"standard\" style:family=\"graphic\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\" draw:marker-start-width=\"7pt\" draw:marker-end-width=\"7pt\"/><style:paragraph-properties fo:margin-left=\"0pt\" fo:margin-right=\"0pt\" fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\" fo:text-indent=\"0pt\"/><style:text-properties fo:font-size=\"18pt\"/></style:style>",
        -1);
    put(&s, styles.b, styles.n);
    free(styles.b);
    putf(&s,
        "</office:styles><office:automatic-styles><style:page-layout style:name=\"PM0\"><style:page-layout-properties fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\" fo:margin-left=\"0pt\" fo:margin-right=\"0pt\" fo:page-width=\"595.3pt\" fo:page-height=\"841.9pt\" style:print-orientation=\"portrait\"/></style:page-layout>"
        "<style:page-layout style:name=\"PM1\"><style:page-layout-properties fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\" fo:margin-left=\"0pt\" fo:margin-right=\"0pt\" fo:page-width=\"%s\" fo:page-height=\"%s\" style:print-orientation=\"%s\"/></style:page-layout>",
        len(d->w), len(d->h), d->w >= d->h ? "landscape" : "portrait");
    put(&s, w->f.master.b, w->f.master.n);
    put(&s,
        "</office:automatic-styles><office:master-styles><draw:layer-set><draw:layer draw:name=\"layout\"/><draw:layer draw:name=\"background\"/><draw:layer draw:name=\"backgroundobjects\"/><draw:layer draw:name=\"controls\"/><draw:layer draw:name=\"measurelines\"/></draw:layer-set>",
        -1);
    put(&s, masters.b, masters.n);
    free(masters.b);
    put(&s, "</office:master-styles></office:document-styles>", -1);
    odf_xml(&w->f, "styles.xml", &s);
    odf_meta(&w->f, d->title, d->author);
    int r = odf_save(&w->f, path), e = errno;
    free(w->named.b);
    free(w->grad);
    free(w->fill);
    free(w);
    errno = e;
    return r;
}
