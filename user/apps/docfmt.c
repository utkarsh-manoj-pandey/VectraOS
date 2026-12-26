// SPDX-License-Identifier: GPL-3.0-or-later
// Reads and writes text documents: docx (Office Open XML), odt, rtf, html, Markdown, plain text; writes PDF.
#include "pdf.h"
#include "rich.h"

static color hex_color(const char *v, color other) {
    if (!v || strlen(v) < 6 || !strcmp(v, "auto")) return other;
    if (*v == '#') v++;
    char *e;
    u32 c = strtoul(v, &e, 16);
    return e - v == 6 ? c ? RGB(c) : RGB(0x000001) : other;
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

// ---- docx, reading ------------------------------------------------------------------------------
struct look {
    struct cattr c;
    struct pattr p;
    int outline;
};

struct dx {
    struct rdoc *d;
    struct zipf *z;
    struct xml *doc, *styles, *nums, *rels, *theme;
    struct {
        const char *id;
        int to;
    } map[400];
    int nmap;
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
                if (!strcmp(v, MARKERS[i].n)) a->hi = RGB(MARKERS[i].c);
        } else if (!strcmp(t, "shd")) a->hi = hex_color(xa(k, "fill"), a->hi);
        else if (!strcmp(t, "vertAlign")) {
            v = xa(k, "val");
            a->fl &= ~(C_SUPER | C_SUB);
            if (v && !strcmp(v, "superscript")) a->fl |= C_SUPER;
            if (v && !strcmp(v, "subscript")) a->fl |= C_SUB;
        }
    }
    if (a->col == RGB(0x000001) || a->col == RGB(0)) a->col = 0;
}

static int list_kind(struct dx *x, const char *id, int lvl) {
    if (!x->nums || !id) return LS_BULLET;
    struct xn *r = xk(x->nums->root, "numbering"), *n = xk(r, "num");
    while (n && strcmp(xa(n, "numId") ? xa(n, "numId") : "", id)) n = xnext(n);
    const char *ab = xa(xk(n, "abstractNumId"), "val");
    if (!ab) return LS_BULLET;
    struct xn *a = xk(r, "abstractNum");
    while (a && strcmp(xa(a, "abstractNumId") ? xa(a, "abstractNumId") : "", ab)) a = xnext(a);
    struct xn *l = xk(a, "lvl");
    while (l && (int)xnum(l, "ilvl", 0) != lvl) l = xnext(l);
    const char *f = xa(xk(l, "numFmt"), "val"), *t = xa(xk(l, "lvlText"), "val");
    if (t && (strstr(t, "☐") || strstr(t, "□"))) return LS_CHECK;
    if (t && (strstr(t, "☑") || strstr(t, "☒"))) return LS_CHECK | 16;
    return !f || !strcmp(f, "bullet") ? LS_BULLET : !strcmp(f, "none") ? LS_NONE : LS_NUMBER;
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
            p->left = clampf(le / 20, 0, 400);
            p->right = clampf(xnum(k, "right", xnum(k, "end", p->right * 20)) / 20, 0, 400);
            if (xa(k, "firstLine")) p->first = xnum(k, "firstLine", 0) / 20;
            if (xa(k, "hanging")) p->first = -xnum(k, "hanging", 0) / 20;
            p->first = clampf(p->first, -p->left, 300);
        } else if (!strcmp(t, "spacing")) {
            p->before = clampf(xnum(k, "before", p->before * 20) / 20, 0, 200);
            p->after = clampf(xnum(k, "after", p->after * 20) / 20, 0, 200);
            v = xa(k, "lineRule");
            if (xa(k, "line")) {
                double q = xnum(k, "line", 240);
                p->line = !v || !strcmp(v, "auto") ? clampf(q / 240, 0.5f, 5)
                                                   : clampf(q / 20 / (l->c.size / 2.0f * 1.2f), 0.7f, 5);
            }
        } else if (!strcmp(t, "numPr")) {
            const char *id = xa(xk(k, "numId"), "val");
            int lv = CLAMP((int)xnum(xk(k, "ilvl"), "val", 0), 0, 8);
            if (id && strcmp(id, "0")) {
                int g = list_kind(x, id, lv);
                p->list = g & 15;
                p->checked = g >> 4;
                p->level = lv;
            } else p->list = 0;
        } else if (!strcmp(t, "pageBreakBefore")) p->page_break = on(k);
        else if (!strcmp(t, "shd")) p->shade = hex_color(xa(k, "fill"), 0);
        else if (!strcmp(t, "outlineLvl")) l->outline = MIN(6, (int)xnum(k, "val", 8) + 1) % 7;
        else if (!strcmp(t, "pBdr")) {
            if (xk(k, "bottom") && !p->rule) p->rule = 2;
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

static void style_look(struct dx *x, const char *id, struct look *l, int depth) {
    struct xn *s = style_node(x, id);
    if (!s || depth > 12) return;
    style_look(x, xa(xk(s, "basedOn"), "val"), l, depth + 1);
    read_rpr(x, xk(s, "rPr"), &l->c);
    read_ppr(x, xk(s, "pPr"), l);
}

static int style_of(struct dx *x, const char *id) {  // number of the style in the document, read when it is used first
    for (int i = 0; i < x->nmap; i++)
        if (id ? x->map[i].id && !strcmp(x->map[i].id, id) : !x->map[i].id) return x->map[i].to;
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
    if (l.p.list) l.p.list = l.p.level = 0;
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
    if (x->nmap < LEN(x->map)) {
        x->map[x->nmap].id = id;
        x->map[x->nmap++].to = to;
    }
    return to;
}

static void push_cur(struct dx *x) {
    if (x->cur) {
        if (x->cur->a.rule == 2) x->cur->a.rule = x->cur->n ? 0 : 1;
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

static void add_pic(struct dx *x, const char *id, double w, double h) {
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
            const char *cs = xa(xk(pr, "rStyle"), "val");
            if (cs) {
                struct look l = { a, { 0 }, 0 };
                style_look(x, cs, &l, 0);
                a = l.c;
            }
            read_rpr(x, pr, &a);
            a.link = x->link;
            a.pic = 0;
            x->at = a;
            for (struct xn *c = k->kid; c; c = c->next) {
                const char *w = c->name;
                if (!w) continue;
                bool hidden = x->field == 1;
                if (!strcmp(w, "t")) {
                    struct str s = { 0 };
                    xtext(c, &s);
                    if (s.n && !hidden) {
                        for (size_t i = 0; i < s.n; i++)
                            if (s.b[i] == '\n' || s.b[i] == '\r' || s.b[i] == '\t') s.b[i] = ' ';
                        rp_add(x->cur, s.b, s.n, a);
                    }
                    free(s.b);
                } else if (!strcmp(w, "tab")) rp_add(x->cur, "\t", 1, a);
                else if (!strcmp(w, "noBreakHyphen")) rp_add(x->cur, "\xE2\x80\x91", 3, a);
                else if (!strcmp(w, "cr")) rp_add(x->cur, "\v", 1, a);
                else if (!strcmp(w, "br")) {
                    const char *ty = xa(c, "type");
                    if (ty && !strcmp(ty, "page")) split_cur(x, true);
                    else rp_add(x->cur, "\v", 1, a);
                } else if (!strcmp(w, "sym")) {
                    const char *v = xa(c, "char");
                    u32 cp = v ? strtoul(v, NULL, 16) : 0;
                    char b[8];
                    if (cp >= 0xF000 && cp < 0xF100) cp = 0x2022;
                    if (cp) rp_add(x->cur, b, utf8_put(b, cp), a);
                } else if (!strcmp(w, "drawing")) {
                    struct xn *bl = deep(c, "blip", 0), *ex = deep(c, "extent", 0);
                    if (bl && xa(bl, "r:embed"))
                        add_pic(x, xa(bl, "r:embed"), xnum(ex, "cx", 0) / 12700, xnum(ex, "cy", 0) / 12700);
                    else x->d->lost |= LOST_SHAPES;
                } else if (!strcmp(w, "pict") || !strcmp(w, "object")) {
                    struct xn *im = deep(c, "imagedata", 0), *sh = deep(c, "shape", 0);
                    if (im) {
                        const char *st = xa(sh, "style"), *pw = st ? strstr(st, "width:") : NULL,
                                   *ph = st ? strstr(st, "height:") : NULL;
                        add_pic(x, xa(im, "r:id"), pw ? atof(pw + 6) : 0, ph ? atof(ph + 7) : 0);
                    } else x->d->lost |= LOST_SHAPES;
                } else if (!strcmp(w, "AlternateContent")) x->d->lost |= LOST_SHAPES;
                else if (!strcmp(w, "footnoteReference") || !strcmp(w, "endnoteReference")) x->d->lost |= LOST_NOTES;
                else if (!strcmp(w, "commentReference")) x->d->lost |= LOST_COMMENTS;
                else if (!strcmp(w, "fldChar")) {
                    const char *ty = xa(c, "fldCharType");
                    if (ty && !strcmp(ty, "begin")) {
                        x->field = 1;
                        x->instr.n = 0;
                        put(&x->instr, "", 0);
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
        else if (!strcmp(t, "fldSimple")) {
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
    int s = style_of(x, xa(xk(pr, "pStyle"), "val"));
    struct look l = { x->d->st[s].c, x->d->st[s].p, 0 };
    read_ppr(x, pr, &l);
    struct para *p = rp_new(x->d, s);
    p->a = l.p;
    p->a.style = s;
    struct xn *sid = style_node(x, xa(xk(pr, "pStyle"), "val"));
    if (!xk(pr, "numPr") && sid && xk(sid, "pPr/numPr")) {
        struct look q = { x->base, x->pbase, 0 };
        read_ppr(x, xk(sid, "pPr"), &q);
        if (!x->d->st[s].outline) {
            p->a.list = q.p.list;
            p->a.level = q.p.level;
        }
    }
    if (p->a.list) {
        p->a.left = p->a.first = 0;
        if (p->a.after == 3) p->a.after = MAX(3, x->d->st[s].p.after);
    }
    if (x->brk) {
        p->a.page_break = 1;
        x->brk = false;
    }
    if (cell) {
        p->a.tbl = cell->tbl;
        p->a.row = cell->row;
        p->a.col = cell->col;
        p->a.span = cell->span;
        p->a.vjoin = cell->vjoin;
        p->a.head = cell->head;
        p->a.shade = cell->shade;
        p->a.page_break = 0;
    }
    struct cattr mark = x->d->st[s].c;
    read_rpr(x, xk(pr, "rPr"), &mark);
    p->r[0].a = mark;
    x->cur = p;
    x->at = x->d->st[s].c;
    runs(x, n, x->d->st[s].c);
    struct xn *sec = xk(pr, "sectPr");
    if (sec) {
        const char *ty = xa(xk(sec, "type"), "val");
        if (!ty || strcmp(ty, "continuous")) x->brk = true;
        if (xnum(xk(sec, "cols"), "num", 1) > 1) x->d->lost |= LOST_COLUMNS;
    }
    push_cur(x);
}

static void blocks(struct dx *x, struct xn *n, const struct pattr *cell, int depth);

static void read_tbl(struct dx *x, struct xn *n) {
    struct rtable *t = rd_table(x->d, 0);
    u32 id = t->id;
    float w[32];
    int cols = 0;
    for (struct xn *g = xk(n, "tblGrid/gridCol"); g && cols < 32; g = xnext(g))
        w[cols++] = clampf(xnum(g, "w", 1440) / 20, 12, 1500);
    struct xn *pr = xk(n, "tblPr"), *b = xk(pr, "tblBorders");
    const char *st = xa(xk(pr, "tblStyle"), "val");
    bool lines = st && strcmp(st, "TableNormal");
    for (struct xn *k = b ? b->kid : NULL; k; k = k->next)
        if (k->name) {
            const char *v = xa(k, "val");
            lines = v && strcmp(v, "none") && strcmp(v, "nil");
            if (lines) break;
        }
    int row = 0;
    for (struct xn *r = xk(n, "tr"); r && row < 5000; r = xnext(r), row++) {
        int col = (int)clampf(xnum(xk(r, "trPr/gridBefore"), "val", 0), 0, 31);
        bool head = xk(r, "trPr/tblHeader") != NULL;
        for (struct xn *c = xk(r, "tc"); c && col < 32; c = xnext(c)) {
            struct xn *cp = xk(c, "tcPr");
            int span = CLAMP((int)xnum(xk(cp, "gridSpan"), "val", 1), 1, 32 - col);
            struct pattr a = { .tbl = id,
                .row = row,
                .col = col,
                .span = span,
                .head = head,
                .shade = hex_color(xa(xk(cp, "shd"), "fill"), 0) };
            struct xn *vm = xk(cp, "vMerge");
            if (vm && !(xa(vm, "val") && !strcmp(xa(vm, "val"), "restart"))) a.vjoin = 1;
            for (struct xn *q = !b && !lines ? xk(cp, "tcBorders") : NULL, *e = q ? q->kid : NULL; e; e = e->next) {
                const char *v = xa(e, "val");
                if (v && strcmp(v, "nil") && strcmp(v, "none")) lines = true;
            }
            if (col + span > cols) {
                for (int i = cols; i < col + span; i++)
                    w[i] = clampf(xnum(xk(cp, "tcW"), "w", 1440) / 20 / span, 12, 1500);
                cols = col + span;
            }
            int was = x->d->np;
            blocks(x, c, &a, 1);
            if (x->d->np == was) {
                struct para *p = rp_new(x->d, 0);
                p->a.tbl = id;
                p->a.row = row;
                p->a.col = col;
                p->a.span = span;
                p->a.vjoin = a.vjoin;
                p->a.shade = a.shade;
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
        t->lines = lines;
        t->pad = clampf(xnum(xk(pr, "tblCellMar/top"), "w", 0) / 20, 0, 40);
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
        else if (!strcmp(t, "AlternateContent")) x->d->lost |= LOST_SHAPES;
    }
}

static void band_text(struct xn *n, struct str *o, int *field, int depth) {  // header or footer as text with {page}
    if (depth > 40) return;
    for (struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "t") && *field != 2) xtext(k, o);
        else if (!strcmp(t, "tab")) {
            if (k->up && k->up->name && !strcmp(k->up->name, "r")) put(o, "|", 1);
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

static int docx_load(struct rdoc *d, struct zipf *z, char *err, int en) {
    struct dx *x = calloc(1, sizeof(*x));
    x->d = d;
    x->z = z;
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
    struct look n = { x->base, x->pbase, 0 };
    if (s) style_look(x, xa(s, "styleId"), &n, 0);
    d->st[0].c = n.c;
    d->st[0].p = n.p;
    x->map[x->nmap].id = NULL;
    x->map[x->nmap++].to = 0;
    blocks(x, body, NULL, 0);
    struct xn *sec = xk(body, "sectPr");
    if (sec) {
        struct xn *g = xk(sec, "pgSz"), *m = xk(sec, "pgMar");
        d->pw = clampf(xnum(g, "w", 11906) / 20, 100, 3000);
        d->ph = clampf(xnum(g, "h", 16838) / 20, 100, 3000);
        d->ml = clampf(xnum(m, "left", 1440) / 20, 0, d->pw * 0.4f);
        d->mr = clampf(xnum(m, "right", 1440) / 20, 0, d->pw * 0.4f);
        d->mt = clampf(fabs(xnum(m, "top", 1440)) / 20, 0, d->ph * 0.4f);
        d->mb = clampf(fabs(xnum(m, "bottom", 1440)) / 20, 0, d->ph * 0.4f);
        if (xnum(xk(sec, "cols"), "num", 1) > 1) d->lost |= LOST_COLUMNS;
        d->skip_first = xk(sec, "titlePg") != NULL;
        for (int f = 0; f < 2; f++)
            for (struct xn *r = xk(sec, f ? "footerReference" : "headerReference"); r; r = xnext(r)) {
                const char *ty = xa(r, "type"), *tg = rel_target(x->rels, xa(r, "r:id"));
                if (!tg || (ty && strcmp(ty, "default"))) continue;
                char p[300];
                snprintf(p, sizeof(p), "word/%s", tg);
                struct xml *h = zip_xml(z, p);
                if (!h) continue;
                struct str o = { 0 };
                int field = 0;
                put(&o, "", 0);
                struct xn *jc = deep(h->root, "jc", 0);
                band_text(h->root, &o, &field, 0);
                const char *al = xa(jc, "val");
                bool bars = strchr(o.b ? o.b : "", '|');
                snprintf(f ? d->foot : d->head, sizeof(d->foot), "%s%s",
                    bars || !al                                      ? ""
                        : !strcmp(al, "center")                      ? "|"
                        : !strcmp(al, "right") || !strcmp(al, "end") ? "||"
                                                                     : "",
                    o.b ? o.b : "");
                free(o.b);
                xml_free(h);
            }
    }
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

static void write_ppr(struct str *o, const struct pattr *a, const struct pattr *b, bool full, bool tight) {
    if (a->shade && !a->tbl && (full || a->shade != b->shade))
        putf(o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", rgb6(a->shade));
    if (full || tight || a->before != b->before || a->after != b->after || a->line != b->line)
        putf(o, "<w:spacing w:before=\"%.0f\" w:after=\"%.0f\" w:line=\"%.0f\" w:lineRule=\"auto\"/>", a->before * 20,
            (tight ? MIN(a->after, 3) : a->after) * 20, (a->line > 0 ? a->line : 1) * 240);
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
    struct str rels;
    int nrel, link0, npics;
    u8 *used;
};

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
        putf(o,
            "<w:r>%s<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/><wp:cNvGraphicFramePr/><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"image%d.%s\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rIdP%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>",
            q, cx, cy, id, id, id, m, k->ext, m, cx, cy);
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
    if (p->a.page_break) put(o, "<w:pageBreakBefore/>", -1);
    if (p->a.list) putf(o, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", p->a.level, num);
    if (p->a.rule)
        put(o, "<w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"A0A6B2\"/></w:pBdr>", -1);
    write_ppr(o, &p->a, b, false, p->a.list && i + 1 < d->np && d->p[i + 1]->a.list);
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
        else if (p->r[r].n) write_run(d, o, p, at, at + p->r[r].n, a, w);
        if (close) put(o, "</w:hyperlink>", -1);
        at += p->r[r].n;
    }
    put(o, "</w:p>", -1);
}

static void write_band(struct str *o, const char *t, bool head) {  // "left|centre|right" with {page} and so on
    putf(o,
        HEAD
        "<w:%s " NS
        "><w:p><w:pPr><w:tabs><w:tab w:val=\"center\" w:pos=\"4513\"/><w:tab w:val=\"right\" w:pos=\"9026\"/></w:tabs></w:pPr>",
        head ? "hdr" : "ftr");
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

static int docx_save(struct rdoc *d, const char *path) {
    // num 1 bullets, 2 empty boxes, 3 ticked boxes, from 4 one for every numbered list
    struct zipw *z = zip_new();
    struct str o = { 0 }, nums = { 0 };
    struct wx w = { .used = calloc(d->npic + 1, 1) };
    int nnum = 2, cur = 0;
    put(&o, HEAD "<w:document " NS "><w:body>", -1);
    nnum = 3;
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i];
#define NUM(I_)                                                                        \
    ({                                                                                 \
        struct para *q_ = d->p[I_], *b_ = (I_) ? d->p[(I_) - 1] : NULL;                \
        int r_ = 0;                                                                    \
        if (q_->a.list == LS_NUMBER) {                                                 \
            bool go_ = false;                                                          \
            for (int k_ = (I_) - 1; k_ >= 0 && b_; k_--) {                             \
                struct para *e_ = d->p[k_];                                            \
                if (!e_->a.list || e_->a.tbl != q_->a.tbl ||                           \
                    (e_->a.tbl && (e_->a.row != q_->a.row || e_->a.col != q_->a.col))) \
                    break;                                                             \
                if (e_->a.list == LS_NUMBER) {                                         \
                    go_ = true;                                                        \
                    break;                                                             \
                }                                                                      \
            }                                                                          \
            if (!go_ || !cur) cur = ++nnum;                                            \
            r_ = cur;                                                                  \
        } else if (q_->a.list == LS_BULLET) r_ = 1;                                    \
        else if (q_->a.list) r_ = q_->a.checked ? 3 : 2;                               \
        r_;                                                                            \
    })
        // two tables in a row would become one
        if (i && p->a.tbl && d->p[i - 1]->a.tbl && d->p[i - 1]->a.tbl != p->a.tbl) put(&o, "<w:p/>", -1);
        if (!p->a.tbl) {
            int n = NUM(i);
            write_para(d, &o, i, n, &w);
            i++;
            continue;
        }
        u32 id = p->a.tbl;
        struct rtable *t = rd_table(d, id), none = { .ncol = 1, .w = { 200 } };
        if (!t) t = &none;
        put(&o, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>", -1);
        static const char *const E[] = { "top", "left", "bottom", "right", "insideH", "insideV" };
        put(&o, "<w:tblBorders>", -1);
        for (int k = 0; k < 6; k++)
            putf(&o, "<w:%s w:val=\"%s\" w:sz=\"4\" w:space=\"0\" w:color=\"B0B5C0\"/>", E[k],
                t->lines ? "single" : "nil");
        put(&o, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar>", -1);
        putf(&o,
            "<w:top w:w=\"%.0f\" w:type=\"dxa\"/><w:left w:w=\"100\" w:type=\"dxa\"/><w:bottom w:w=\"%.0f\" w:type=\"dxa\"/><w:right w:w=\"100\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>",
            t->pad * 20, t->pad * 20);
        for (int k = 0; k < t->ncol; k++) putf(&o, "<w:gridCol w:w=\"%.0f\"/>", t->w[k] * 20);
        put(&o, "</w:tblGrid>", -1);
        while (i < d->np && d->p[i]->a.tbl == id) {
            int row = d->p[i]->a.row, at = 0;
            put(&o, "<w:tr>", -1);
            if (d->p[i]->a.head) put(&o, "<w:trPr><w:tblHeader/></w:trPr>", -1);
            while (i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == row) {
                struct pattr a = d->p[i]->a;
                for (; at < a.col; at++)
                    put(&o, "<w:tc><w:tcPr><w:tcW w:w=\"0\" w:type=\"auto\"/></w:tcPr><w:p/></w:tc>", -1);
                int span = MAX(1, a.span);
                float cw = 0;
                for (int k = a.col; k < a.col + span && k < t->ncol; k++) cw += t->w[k];
                putf(&o, "<w:tc><w:tcPr><w:tcW w:w=\"%.0f\" w:type=\"dxa\"/>", cw * 20);
                if (span > 1) putf(&o, "<w:gridSpan w:val=\"%d\"/>", span);
                bool below = false;
                for (int k = i + 1; k < d->np && d->p[k]->a.tbl == id && d->p[k]->a.row <= row + 1; k++)
                    if (d->p[k]->a.row == row + 1 && d->p[k]->a.col == a.col && d->p[k]->a.vjoin) below = true;
                if (a.vjoin) put(&o, "<w:vMerge/>", -1);
                else if (below) put(&o, "<w:vMerge w:val=\"restart\"/>", -1);
                if (a.shade) putf(&o, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", rgb6(a.shade));
                put(&o, "</w:tcPr>", -1);
                for (; i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == row && d->p[i]->a.col == a.col; i++) {
                    int n = NUM(i);
                    write_para(d, &o, i, n, &w);
                }
                put(&o, "</w:tc>", -1);
                at = a.col + span;
            }
            put(&o, "</w:tr>", -1);
        }
        put(&o, "</w:tbl>", -1);
    }
#undef NUM
    bool land = d->pw > d->ph;
    put(&o, "<w:sectPr>", -1);
    if (*d->head) put(&o, "<w:headerReference w:type=\"default\" r:id=\"rIdH\"/>", -1);
    if (*d->foot) put(&o, "<w:footerReference w:type=\"default\" r:id=\"rIdF\"/>", -1);
    putf(&o,
        "<w:pgSz w:w=\"%.0f\" w:h=\"%.0f\"%s/><w:pgMar w:top=\"%.0f\" w:right=\"%.0f\" w:bottom=\"%.0f\" w:left=\"%.0f\" w:header=\"700\" w:footer=\"700\" w:gutter=\"0\"/>",
        d->pw * 20, d->ph * 20, land ? " w:orient=\"landscape\"" : "", d->mt * 20, d->mr * 20, d->mb * 20, d->ml * 20);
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
    if (*d->head) put(&c, PART("header1", "header"), -1);
    if (*d->foot) put(&c, PART("footer1", "footer"), -1);
    put(&c, "</Types>", -1);
    zip_put(z, "[Content_Types].xml", c.b, c.n, true);
    c.n = 0;
#define REL(I, T, G)                                                                                           \
    "<Relationship Id=\"" I "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" T \
    "\" Target=\"" G "\"/>"
    put(&c, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    put(&c, REL("rId1", "officeDocument", "word/document.xml"), -1);
    put(&c,
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>",
        -1);
    zip_put(z, "_rels/.rels", c.b, c.n, true);
    c.n = 0;
    zip_put(z, "word/document.xml", o.b, o.n, true);
    put(&c, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    put(&c, REL("rId1", "styles", "styles.xml") REL("rId2", "numbering", "numbering.xml"), -1);
    put(&c, REL("rId3", "fontTable", "fontTable.xml"), -1);
    if (*d->head) put(&c, REL("rIdH", "header", "header1.xml"), -1);
    if (*d->foot) put(&c, REL("rIdF", "footer", "footer1.xml"), -1);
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
    c.n = 0;
    if (*d->head) {
        write_band(&c, d->head, true);
        zip_put(z, "word/header1.xml", c.b, c.n, true);
        c.n = 0;
    }
    if (*d->foot) {
        write_band(&c, d->foot, false);
        zip_put(z, "word/footer1.xml", c.b, c.n, true);
        c.n = 0;
    }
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
        if (d->st[i].outline) put(&c, "<w:keepNext/>", -1);
        if (i == S_QUOTE)
            put(&c, "<w:pBdr><w:left w:val=\"single\" w:sz=\"12\" w:space=\"6\" w:color=\"C5CAD6\"/></w:pBdr>", -1);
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
    for (int k = 0; k < 4; k++) {
        putf(&c, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", k);
        for (int l = 0; l < 9; l++) {
            static const char *const B[] = { "•", "◦", "▪" }, *const F[] = { "decimal", "lowerLetter", "lowerRoman" };
            putf(&c, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"1\"/><w:numFmt w:val=\"%s\"/><w:lvlText w:val=\"", l,
                k == 3 ? F[l % 3] : "bullet");
            if (k == 3) putf(&c, "%%%d.", l + 1);
            else put(&c, k == 0 ? B[l % 3] : k == 1 ? "☐" : "☑", -1);
            putf(&c, "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"320\"/></w:pPr></w:lvl>",
                400 * (l + 1));
        }
        put(&c, "</w:abstractNum>", -1);
    }
    for (int k = 1; k <= nnum; k++) {
        putf(&c, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/>", k, k > 3 ? 3 : k - 1);
        if (k > 3) put(&c, "<w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"1\"/></w:lvlOverride>", -1);
        put(&c, "</w:num>", -1);
    }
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
    bool tick;
};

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
        if ((v = xa(t, "line-height")) && strchr(v, '%')) p->line = clampf(atof(v) / 100, 0.6f, 5);
        if ((v = xa(t, "break-before")) && !strcmp(v, "page")) p->page_break = 1;
        if ((v = xa(t, "background-color"))) p->shade = hex_color(v, 0);
    }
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
        } else if (!strcmp(t, "note")) x->d->lost |= LOST_NOTES;
        else if (!strcmp(t, "annotation")) x->d->lost |= LOST_COMMENTS;
        else if (!strcmp(t, "frame")) {
            const char *h = xa(xk(k, "image"), "href");
            size_t m;
            char *b = h ? zip_get(x->z, h, &m) : NULL;
            int p = b ? rd_pic(x->d, b, m, file_ext(h), len_pt(xa(k, "width"), 0), len_pt(xa(k, "height"), 0)) : 0;
            free(b);
            if (p) {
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

static void odt_blocks(struct ox *x, struct xn *n, const struct pattr *cell, int depth) {
    if (depth > 40) return;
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
            if (x->level) {
                p->a.list = x->list;
                p->a.checked = x->list == LS_CHECK && x->tick;
                p->a.level = MIN(8, x->level - 1);
                p->a.left = p->a.first = 0;
            }
            if (cell) {
                p->a.tbl = cell->tbl;
                p->a.row = cell->row;
                p->a.col = cell->col;
                p->a.span = cell->span;
                p->a.head = cell->head;
                p->a.shade = cell->shade;
                p->a.page_break = 0;
            }
            p->r[0].a = a;
            x->cur = p;
            odt_runs(x, k, a);
            rd_push(x->d, p);
        } else if (!strcmp(t, "list")) {
            int was = x->list;
            const char *sn = xa(k, "style-name");
            if (sn) {
                x->list = LS_BULLET;
                struct xml *f[2] = { x->con, x->sty };
                for (int i = 0; i < 2; i++)
                    if (f[i]) {
                        static const char *const W[] = { "document-content/automatic-styles",
                            "document-styles/styles" };
                        struct xn *s = xk(f[i]->root, W[i]);
                        for (s = s ? s->kid : NULL; s; s = s->next)
                            if (s->name && !strcmp(s->name, "list-style") && xa(s, "name") &&
                                !strcmp(xa(s, "name"), sn) && s->kid) {
                                struct xn *q = s->kid;
                                while (q && !q->name) q = q->next;
                                const char *bc = xa(q, "bullet-char");
                                if (q && !strcmp(q->name, "list-level-style-number")) x->list = LS_NUMBER;
                                x->tick = bc && (!strcmp(bc, "☑") || !strcmp(bc, "☒"));
                                if (bc && (x->tick || !strcmp(bc, "☐"))) x->list = LS_CHECK;
                            }
                    }
            }
            x->level++;
            for (struct xn *i = k->kid; i; i = i->next)
                if (i->name && (!strcmp(i->name, "list-item") || !strcmp(i->name, "list-header")))
                    odt_blocks(x, i, cell, depth + 1);
            x->level--;
            x->list = was;
        } else if (!strcmp(t, "table") && !cell) {
            struct rtable *tb = rd_table(x->d, 0);
            u32 id = tb->id;
            int cols = 0, row = 0;
            for (struct xn *c = xk(k, "table-column"); c; c = xnext(c)) {
                struct xn *q = odt_style(x, xa(c, "style-name"), "table-column");
                float w = len_pt(xa(xk(q, "table-column-properties"), "column-width"), 90);
                for (int i = MIN(32, (int)xnum(c, "number-columns-repeated", 1)); i > 0 && cols < 32; i--)
                    tb->w[cols++] = clampf(w, 12, 1500);
            }
            tb->ncol = MAX(1, cols);
            if (!cols) tb->w[0] = 100;
            tb->lines = false;
            tb->pad = 0;
            for (int pass = 0; pass < 2; pass++)
                for (struct xn *r = pass ? xk(k, "table-row") : xk(k, "table-header-rows/table-row"); r && row < 5000;
                    r = xnext(r), row++) {
                    int col = 0;
                    for (struct xn *c = r->kid; c && col < tb->ncol; c = c->next) {
                        if (!c->name || (strcmp(c->name, "table-cell") && strcmp(c->name, "covered-table-cell")))
                            continue;
                        if (*c->name == 'c') { continue; }
                        struct pattr a = { .tbl = id,
                            .row = row,
                            .col = col,
                            .span = CLAMP((int)xnum(c, "number-columns-spanned", 1), 1, 32 - col),
                            .head = !pass };
                        struct xn *q = odt_style(x, xa(c, "style-name"), "table-cell");
                        struct xn *cp = xk(q, "table-cell-properties");
                        a.shade = hex_color(xa(cp, "background-color"), 0);
                        static const char *const B[] = { "border", "border-left", "border-top", "border-bottom",
                            "border-right" };
                        tb = rd_table(x->d, id);
                        for (int i = 0; i < 5; i++) {
                            const char *v = xa(cp, B[i]);
                            if (v && strcmp(v, "none")) tb->lines = true;
                        }
                        tb->pad =
                            MAX(tb->pad, clampf(len_pt(xa(cp, "padding"), len_pt(xa(cp, "padding-top"), 0)), 0, 40));
                        int was = x->d->np, lv = x->level;
                        x->level = 0;
                        odt_blocks(x, c, &a, depth + 1);
                        x->level = lv;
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
                        col += a.span;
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
    if (x.sty) {
        struct xn *s = xk(x.sty->root, "document-styles/styles/default-style");
        while (s && strcmp(xa(s, "family") ? xa(s, "family") : "", "paragraph")) s = xnext(s);
        struct xn *t = xk(s, "text-properties");
        const char *v;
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
    xml_free(x.con);
    xml_free(x.sty);
    return 0;
}

// ---- html and Markdown, reading -----------------------------------------------------------------
struct hx {
    struct rdoc *d;
    struct para *cur;
    int list, level;
    bool check, checked, space;
    struct pattr cell;
    int depth;
};

static void h_end(struct hx *x) {
    if (x->cur) {
        struct para *q = x->cur;
        if (q->a.list && q->n >= 4 && (!memcmp(q->s, "☐ ", 4) || !memcmp(q->s, "☑ ", 4))) {
            q->a.checked = q->s[2] == "☑"[2];
            q->a.list = LS_CHECK;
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
        if (x->level) {
            p->a.list = x->check ? LS_CHECK : x->list;
            p->a.checked = x->checked;
            p->a.level = MIN(8, x->level - 1);
        }
        if (x->cell.tbl) {
            p->a.tbl = x->cell.tbl;
            p->a.row = x->cell.row;
            p->a.col = x->cell.col;
            p->a.span = x->cell.span;
            p->a.head = x->cell.head;
            p->a.shade = x->cell.shade;
            p->a.after = 0;
        }
        x->cur = p;
        x->space = true;
    }
    return x->cur;
}

static const char *doc_dir;  // folder of the page that is being opened, for its pictures; NULL for pasted text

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
    if (!u) return 0;
    if (!strncmp(u, "data:image/", 11) && (c = strstr(u, ";base64,"))) {
        char ex[8];
        snprintf(ex, sizeof(ex), "%.*s", (int)MIN(strcspn(u + 11, ";"), 4), u + 11);
        u8 *o = un64(c + 8, &n);
        pic = rd_pic(d, o, n, ex, 0, 0);
        free(o);
    } else if (doc_dir && *u && *u != '/' && !strstr(u, "..") && strcspn(u, ":") >= strcspn(u, "/")) {
        char p[1200], *q = p + snprintf(p, sizeof(p), "%s/", doc_dir);
        unsigned v;
        struct stat st;
        while (*u && *u != '?' && *u != '#' && q < p + sizeof(p) - 1)
            if (*u == '%' && isxdigit((u8)u[1]) && isxdigit((u8)u[2]) && sscanf(u + 1, "%2x", &v) == 1 && v) {
                *q++ = v;
                u += 3;
            } else *q++ = *u++;
        *q = 0;
        if (!stat(p, &st) && S_ISREG(st.st_mode) && st.st_size < 64 << 20) {
            char *b = read_file(p, &n);
            if (b) pic = rd_pic(d, b, n, file_ext(p), 0, 0);
            free(b);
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
            if (u && *u && *u != '#') {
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
        case T_img: {
            const char *t = attr(k, "alt");
            int pic = h_pic(x->d, k);
            if (pic) {
                struct cattr g = a;
                g.pic = pic;
                g.link = 0;
                rp_add(h_para(x, style), "\xEF\xBF\xBC", 3, g);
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
            st = S_H1 + MIN(k->tag - T_h1, 3);
            b = x->d->st[st].c;
            h_walk(x, k, b, st, false);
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
            int was = x->list;
            x->list = k->tag == T_ol ? LS_NUMBER : LS_BULLET;
            x->level++;
            h_walk(x, k, a, style, false);
            h_end(x);
            x->level--;
            x->list = was;
            continue;
        }
        case T_li: {
            h_end(x);
            x->check = x->checked = false;
            if (!x->level) x->level = 1, x->list = LS_BULLET;
            h_walk(x, k, a, style, false);
            h_end(x);
            x->check = false;
            continue;
        }
        case T_table:
            if (x->cell.tbl) break;
            {
                h_end(x);
                int cols = 0, row = 0;
                for (struct node *r = k; r; r = next_node(r, k))
                    if (r->tag == T_tr) {
                        int c = 0;
                        for (struct node *q = r->first; q; q = q->next)
                            if (q->tag == T_td || q->tag == T_th) c++;
                        cols = MAX(cols, c);
                    }
                cols = CLAMP(cols, 1, 32);
                struct rtable *t = rd_table(x->d, 0);
                u32 id = t->id;
                t->ncol = cols;
                for (int i = 0; i < cols; i++) t->w[i] = (x->d->pw - x->d->ml - x->d->mr) / cols;
                int lv = x->level;
                x->level = 0;
                for (struct node *r = k; r; r = next_node(r, k))
                    if (r->tag == T_tr) {
                        int c = 0;
                        for (struct node *q = r->first; q && c < cols; q = q->next)
                            if (q->tag == T_td || q->tag == T_th) {
                                bool h = q->tag == T_th;
                                x->cell = (struct pattr){ .tbl = id,
                                    .row = row,
                                    .col = c,
                                    .span = 1,
                                    .head = h && !row,
                                    .shade = h ? RGB(0xEEF1F6) : 0 };
                                struct cattr g = a;
                                if (h) g.fl |= C_BOLD;
                                int was = x->d->np;
                                const char *al = attr(q, "style");
                                h_walk(x, q, g, 0, false);
                                h_end(x);
                                if (x->d->np == was) {
                                    h_para(x, 0);
                                    h_end(x);
                                }
                                if (al && strstr(al, "text-align"))
                                    for (int i = was; i < x->d->np; i++)
                                        x->d->p[i]->a.align = strstr(al, "center") ? A_CENTER
                                            : strstr(al, "right")                  ? A_RIGHT
                                                                                   : 0;
                                c++;
                            }
                        row++;
                    }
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
            h_walk(x, k, ps != style ? x->d->st[ps].c : a, ps, pre);
            const char *al = attr(k, "style");
            if (x->cur && al && (al = strstr(al, "text-align:")))
                x->cur->a.align = !strncmp(al + 11, "center", 6) ? A_CENTER
                    : !strncmp(al + 11, "right", 5)              ? A_RIGHT
                    : !strncmp(al + 11, "justify", 7)            ? A_JUSTIFY
                                                                 : 0;
            if (x->cur && k->tag == T_center) x->cur->a.align = A_CENTER;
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

void doc_markdown(struct rdoc *d, const char *t) {
    char *h = markdown_html(t, strlen(t));
    html_into(d, h, strlen(h));
    free(h);
}

// ---- rtf, reading -------------------------------------------------------------------------------
enum { R_BODY, R_SKIP, R_FONTS, R_COLORS, R_PICT, R_STYLES, R_LIST, R_BAND, R_FIELD };  // where text goes

struct rstate {
    struct cattr a;
    struct pattr p;
    int to, uc;
    bool intbl, drop;
};

struct rtf {
    struct rdoc *d;
    struct rstate s[128];
    int sp;
    struct para *p;
    struct str t, name, mark, field, pic, band;
    u16 high[128];
    int font[256], face, deff;
    color col[256];
    int nc, r, g, b;
    struct {
        int style, font;
    } sty[256];
    int cur_style, nib, skip, level;
    const char *ext;
    float pw, ph;
    u32 hi, tbl;
    int row, cell, ncx;
    float cx[32];
    color cs[33];
    bool foot, lines, seen[S_FIXED];
};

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
        char *m = x->mark.b;
        while (*m == ' ') m++;
        p->a.list = !strncmp(m, "☐", 3) || !strncmp(m, "☑", 3) || !strncmp(m, "☒", 3) ? LS_CHECK
            : isalnum((u8)*m) || *m == '('                                            ? LS_NUMBER
                                                                                      : LS_BULLET;
        p->a.checked = p->a.list == LS_CHECK && strncmp(m, "☐", 3);
        p->a.level = x->level;
        p->a.left = p->a.first = 0;
        x->mark.n = 0;
    }
    if (!s->intbl && !cell) x->tbl = 0;
    else {
        if (!x->tbl) {
            struct rtable *n = rd_table(d, 0);
            n->pad = 1;
            n->lines = x->lines;
            x->tbl = n->id;
            x->row = x->cell = 0;
        }
        struct rtable *t = rd_table(d, x->tbl);
        int c = MIN(x->cell, 31);
        if (t->ncol <= c) {
            for (int i = t->ncol; i <= c; i++) t->w[i] = i < x->ncx ? MAX(12, x->cx[i] - (i ? x->cx[i - 1] : 0)) : 90;
            t->ncol = c + 1;
        }
        p->a.tbl = x->tbl;
        p->a.row = x->row;
        p->a.col = c;
        p->a.span = 1;
        p->a.shade = x->cs[c];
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
    x->p = rp_new(d, 0);
    x->p->r[0].a = s->a;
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
            x->col[x->nc] = x->nc && v ? RGB(v) : 0;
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
    static const u16 W[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160,
        0x2039, 0x152, 0x8D, 0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122,
        0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178 };
    for (int k = 0; k < 128; k++) x->high[k] = k < 32 ? W[k] : 128 + k;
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
            if ((u8)c >= 32) rtf_char(x, (u8)c >= 128 ? x->high[(u8)c - 128] : (u8)c);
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
                    u32 v = strtoul(h, NULL, 16) & 255;
                    rtf_char(x, v >= 128 ? x->high[v - 128] : v);
                }
            } else if (c == '*') {
                size_t k = i;
                while (k < n && s[k] == ' ') k++;
                if (strncmp(s + MIN(k, n), "\\fldinst", 8) && strncmp(s + MIN(k, n), "\\shppict", 8)) q->to = R_SKIP;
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
        if (q->to == R_SKIP) continue;
        K("ansicpg") {
            if (v != 1252 && v >= 1250 && v <= 1258)
                for (int k = 0; k < 128; k++) {
                    char b = 128 + k;
                    size_t m;
                    char *u = to_utf8(&b, 1, sfmt("windows-%d", v), "text/plain", &m);
                    u32 cp;
                    if (utf8_get(u, &cp) && cp < 0x10000) x->high[k] = cp;
                    free(u);
                }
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
        static const char *const NO[] = { "info", "headerf", "footerf", "headerl", "footerl", "footnote", "object",
            "listtable", "listoverridetable", "nonshppict", "pnseclvl", "themedata", "annotation", "bkmkstart",
            "bkmkend", "xe", "tc", "generator", "nonesttables" };
        bool no = false;
        for (int k = 0; k < LEN(NO); k++)
            if (!strcmp(w, NO[k])) no = true;
        if (no) {
            q->to = R_SKIP;
            if (!strcmp(w, "footnote")) d->lost |= LOST_NOTES;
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
                x->name.n = 0;
            }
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
            rtf_para(x, true);
            x->cell++;
            continue;
        }
        K("row") {
            x->row++;
            x->cell = 0;
            continue;
        }
        K("trowd") {
            x->ncx = 0;
            x->lines = false;
            memset(x->cs, 0, sizeof(x->cs));
            continue;
        }
        K("cellx") {
            if (x->ncx < 32) x->cx[x->ncx++] = v / 20.0f;
            continue;
        }
        if (!strncmp(w, "clbrdr", 6)) {
            x->lines = true;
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
        K("plain") *a = (struct cattr){ .size = 24, .font = x->deff >= 0 ? x->font[x->deff] : 1, .link = a->link };
        K("ulnone") a->fl &= ~C_UNDER;
        K("nosupersub") a->fl &= ~(C_SUPER | C_SUB);
        K("fs") a->size = CLAMP(v, 4, 800);
        K("f") a->font = x->font[CLAMP(v, 0, 255)];
        K("cf") a->col = v > 0 && v < x->nc ? x->col[v] : 0;
        if (!strcmp(w, "highlight") || !strcmp(w, "cb") || !strcmp(w, "chcbpat"))
            a->hi = v > 0 && v < x->nc ? x->col[v] : 0;
        K("pard") {
            *p = (struct pattr){ .line = 1 };
            q->intbl = false;
            x->level = 0;
        }
        K("s") if (v >= 0 && v < 256) {
            p->style = x->sty[v].style;
            a->font = x->sty[v].font;
        }
        K("intbl") q->intbl = true;
        K("ilvl") x->level = CLAMP(v, 0, 8);
        K("outlinelevel") if (v < 4 && !p->style) p->style = S_H1 + MAX(v, 0);
        K("cbpat") p->shade = v > 0 && v < x->nc ? x->col[v] : 0;
        K("pagebb") p->page_break = v != 0;
        K("qc") p->align = A_CENTER;
        K("qr") p->align = A_RIGHT;
        K("qj") p->align = A_JUSTIFY;
        K("ql") p->align = 0;
        K("li") p->left = clampf(v / 20.0f, 0, 400);
        K("ri") p->right = clampf(v / 20.0f, 0, 400);
        K("fi") p->first = clampf(v / 20.0f, -100, 300);
        K("sb") p->before = clampf(v / 20.0f, 0, 200);
        K("sa") p->after = clampf(v / 20.0f, 0, 200);
        K("sl") if (v > 0) p->line = clampf(v / 240.0f, 0.6f, 5);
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
    if (x->p->n) rtf_para(x, false);
    rp_free(x->p);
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

static void html_text(struct rdoc *d, struct str *o, const struct para *p) {
    int at = 0;
    struct cattr base = d->st[p->a.style].c;
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        int n = p->r[r].n;
        const char *s = p->s + at;
        at += n;
        if (!n) continue;
        if (a.pic && a.pic <= d->npic) {
            struct rpic *k = &d->pic[a.pic - 1];
            putf(o, "<img width=\"%.0f\" height=\"%.0f\" alt=\"\" src=\"data:image/%s;base64,", k->w / 0.75f,
                k->h / 0.75f, !strcmp(k->ext, "jpg") ? "jpeg" : k->ext);
            b64(o, k->data, k->n);
            put(o, "\">", -1);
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
                if (i > from) esc(o, s + from, i - from);
                if (i < n) put(o, "<br>", 4);
                from = i + 1;
            }
        for (int i = 5; i >= 0; i--)
            if (f & T_[i].f) putf(o, "</%s>", T_[i].t);
        if (c.n) put(o, "</span>", 7);
        if (a.link && a.link <= d->nlink) put(o, "</a>", 4);
        free(c.b);
    }
}

static int html_save(struct rdoc *d, const char *path) {
    struct str o = { 0 };
    put(&o, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>", -1);
    esc(&o, *d->title ? d->title : base_name(path), -1);
    putf(&o,
        "</title>\n<style>body{max-width:44em;margin:2em auto;padding:0 1em;font:%gpt/1.45 '%s',sans-serif}table{border-collapse:collapse}td,th{border:1px solid #bbb;padding:4px 8px;vertical-align:top;text-align:left}pre{background:#f2f4f7;padding:8px}blockquote{border-left:3px solid #ccc;margin-left:0;padding-left:1em;color:#475467}.title{font-size:26pt;font-weight:bold}.subtitle{font-size:14pt;color:#667085}.caption{font-size:9pt;font-style:italic}</style></head><body>\n",
        d->st[0].c.size / 2.0, d->font[d->st[0].c.font]);
    int open[10], no = 0;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL, *e = i + 1 < d->np ? d->p[i + 1] : NULL;
        bool nt = p->a.tbl && (!b || b->a.tbl != p->a.tbl), nr = nt || (p->a.tbl && b->a.row != p->a.row),
             nc = nr || (p->a.tbl && b->a.col != p->a.col);
        if (nc || !p->a.list)
            while (no) putf(&o, "</li></%s>\n", open[--no] ? "ol" : "ul");
        if (nt) put(&o, "<table>\n", -1);
        if (nr) put(&o, "<tr>", 4);
        if (nc) {
            putf(&o, "<%s", p->a.head ? "th" : "td");
            if (p->a.span > 1) putf(&o, " colspan=\"%d\"", p->a.span);
            if (p->a.shade) putf(&o, " style=\"background:#%06X\"", rgb6(p->a.shade));
            put(&o, ">", 1);
        }
        static const char *const AL[] = { "", " style=\"text-align:center\"", " style=\"text-align:right\"",
            " style=\"text-align:justify\"" };
        const char *al = AL[p->a.align & 3];
        int s = p->a.style, h = d->st[s].outline;
        if (p->a.rule) put(&o, "<hr>\n", -1);
        else if (p->a.list) {
            int lv = MIN(p->a.level + 1, 9);
            while (no > lv) putf(&o, "</li></%s>\n", open[--no] ? "ol" : "ul");
            if (no == lv && open[no - 1] != (p->a.list == LS_NUMBER))
                putf(&o, "</li></%s>\n", open[--no] ? "ol" : "ul");
            else if (no == lv) put(&o, "</li>\n", -1);
            while (no < lv) {
                open[no] = p->a.list == LS_NUMBER;
                putf(&o, "<%s>", open[no++] ? "ol" : "ul");
                if (no < lv) put(&o, "<li>", 4);
            }
            put(&o, "<li>", 4);
            if (p->a.list == LS_CHECK)
                putf(&o, "<input type=\"checkbox\"%s disabled> ", p->a.checked ? " checked" : "");
            html_text(d, &o, p);
        } else if (s == S_CODE) {
            if (!b || b->a.style != S_CODE || nc) put(&o, "<pre>", 5);
            html_text(d, &o, p);
            put(&o,
                e && e->a.style == S_CODE && !(p->a.tbl != e->a.tbl || p->a.col != e->a.col || p->a.row != e->a.row)
                    ? "\n"
                    : "</pre>\n",
                -1);
        } else if (h) {
            putf(&o, "<h%d%s>", h, al);
            html_text(d, &o, p);
            putf(&o, "</h%d>\n", h);
        } else if (s == S_QUOTE) {
            put(&o, "<blockquote>", -1);
            html_text(d, &o, p);
            put(&o, "</blockquote>\n", -1);
        } else if (p->a.tbl && !al[0]) {
            html_text(d, &o, p);
            if (e && e->a.tbl == p->a.tbl && e->a.row == p->a.row && e->a.col == p->a.col) put(&o, "<br>", 4);
        } else {
            putf(&o, "<p%s%s>",
                s == S_TITLE          ? " class=\"title\""
                    : s == S_SUBTITLE ? " class=\"subtitle\""
                    : s == S_CAPTION  ? " class=\"caption\""
                                      : "",
                al);
            html_text(d, &o, p);
            put(&o, "</p>\n", -1);
        }
        if (p->a.tbl) {
            bool ec = !e || e->a.tbl != p->a.tbl || e->a.row != p->a.row || e->a.col != p->a.col,
                 er = !e || e->a.tbl != p->a.tbl || e->a.row != p->a.row, et = !e || e->a.tbl != p->a.tbl;
            if (ec) {
                while (no) putf(&o, "</li></%s>\n", open[--no] ? "ol" : "ul");
                putf(&o, "</%s>", p->a.head ? "th" : "td");
            }
            if (er) put(&o, "</tr>\n", -1);
            if (et) put(&o, "</table>\n", -1);
        }
    }
    while (no) putf(&o, "</li></%s>\n", open[--no] ? "ol" : "ul");
    put(&o, "</body></html>\n", -1);
    int r = write_file(path, o.b, o.n);
    free(o.b);
    return r;
}

static void md_text(struct rdoc *d, struct str *o, const struct para *p, bool raw) {
    int at = 0;
    struct cattr base = d->st[p->a.style].c;
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        int n = p->r[r].n;
        const char *s = p->s + at;
        at += n;
        if (!n || a.pic) continue;
        if (raw) {
            put(o, s, n);
            continue;
        }
        int f = a.fl & ~(base.fl & 3), x = 0, y = n;
        while (x < n && s[x] == ' ') x++;
        while (y > x && s[y - 1] == ' ') y--;
        put(o, s, x);
        if (x == n) continue;
        bool code = rd_family(d->font[a.font]) == 2 && a.font != base.font;
        const char *m = code ? "`" : (f & 3) == 3 ? "***" : f & C_BOLD ? "**" : f & C_ITALIC ? "*" : "";
        if (a.link && a.link <= d->nlink) put(o, "[", 1);
        if (f & C_STRIKE && !code) put(o, "~~", 2);
        put(o, m, -1);
        for (int i = x; i < y; i++) {
            if (s[i] == '\v') {
                put(o, "  \n", 3);
                continue;
            }
            if (!code && (strchr("*_`[]\\<", s[i]) || (s[i] == '|' && p->a.tbl) || (s[i] == '#' && !i && !r)))
                put(o, "\\", 1);
            put(o, s + i, 1);
        }
        put(o, m, -1);
        if (f & C_STRIKE && !code) put(o, "~~", 2);
        if (a.link && a.link <= d->nlink) putf(o, "](%s)", d->link[a.link - 1]);
        put(o, s + y, n - y);
    }
}

static int md_save(struct rdoc *d, const char *path) {
    struct str o = { 0 };
    put(&o, "", 0);
    rd_layout(d);
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL, *e = i + 1 < d->np ? d->p[i + 1] : NULL;
        int h = d->st[p->a.style].outline;
        if (p->a.tbl) {
            bool nr = !b || b->a.tbl != p->a.tbl || b->a.row != p->a.row, nc = nr || b->a.col != p->a.col;
            if (nr) put(&o, "| ", 2);
            else put(&o, nc ? "" : "<br>", -1);
            md_text(d, &o, p, false);
            if (!e || e->a.tbl != p->a.tbl || e->a.col != p->a.col || e->a.row != p->a.row)
                put(&o, !e || e->a.tbl != p->a.tbl || e->a.row != p->a.row ? " |" : " | ", -1);
            if (!e || e->a.tbl != p->a.tbl || e->a.row != p->a.row) {
                put(&o, "\n", 1);
                if (!p->a.row) {
                    struct rtable *t = rd_table(d, p->a.tbl);
                    put(&o, "|", 1);
                    for (int k = 0; t && k < t->ncol; k++) put(&o, "---|", 4);
                    put(&o, "\n", 1);
                }
            }
            if (!e || e->a.tbl != p->a.tbl) put(&o, "\n", 1);
            continue;
        }
        if (p->a.rule) {
            put(&o, "---\n\n", -1);
            continue;
        }
        if (p->a.style == S_CODE) {
            if (!b || b->a.style != S_CODE) put(&o, "```\n", 4);
            md_text(d, &o, p, true);
            put(&o, "\n", 1);
            if (!e || e->a.style != S_CODE) put(&o, "```\n\n", 5);
            continue;
        }
        if (p->a.list) {
            for (int k = 0; k < p->a.level; k++) put(&o, "    ", 4);
            if (p->a.list == LS_NUMBER) putf(&o, "%d. ", p->num);
            else put(&o, p->a.list == LS_CHECK ? p->a.checked ? "- [x] " : "- [ ] " : "- ", -1);
            md_text(d, &o, p, false);
            int k = i;
            if (e && e->a.list)
                while (k >= 0 && d->p[k]->a.list && !d->p[k]->a.tbl && d->p[k]->a.level > e->a.level) k--;
            bool more = e && e->a.list &&
                (e->a.level > p->a.level || k < 0 || d->p[k]->a.level != e->a.level ||
                    (d->p[k]->a.list == LS_NUMBER) == (e->a.list == LS_NUMBER));
            put(&o, more ? "\n" : "\n\n", -1);
            continue;
        }
        if (!p->n) continue;
        if (h || p->a.style == S_TITLE) {
            for (int k = 0; k < (h ? h : 1); k++) put(&o, "#", 1);
            put(&o, " ", 1);
        }
        if (p->a.style == S_QUOTE) put(&o, "> ", 2);
        md_text(d, &o, p, false);
        put(&o, "\n\n", 2);
    }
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
        extern void doc_band(struct canvas *, struct rdoc *, int, float, float, float);
        doc_band(c, d, g, 0, 0, 1);
        for (int i = 0; i < d->np; i++) {
            struct para *p = d->p[i];
            if (!p->nl || p->l[0].y > (g + 1) * step || p->l[p->nl - 1].y + p->l[p->nl - 1].h < g * step) continue;
            if (d->st[p->a.style].outline && p->n && rd_page_of(d, p->l[0].y) == g) {
                char *t = strndup(p->s, p->n);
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
    doc_pages(d, f);
    return pdf_save(f, path);
}

// ---- opening and saving -------------------------------------------------------------------------
int doc_load(struct rdoc *d, const char *path, char *err, int en) {
    size_t n;
    char *b = read_file(path, &n);
    if (!b) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    const char *x = file_ext(path);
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
            char *m = zip_get(z, "content.xml", NULL);
            r = m ? odt_load(d, z, err, en) : docx_load(d, z, err, en);
            free(m);
            zip_close(z);
        }
    } else if (n > 5 && !memcmp(b, "{\\rtf", 5)) r = rtf_load(d, b, n);
    else if (n > 8 && !memcmp(b, "\xD0\xCF\x11\xE0", 4)) {
        snprintf(
            err, en, "This is the old .doc format of Word 97, or a document with a password. Save it as .docx first.");
        r = -1;
    } else if (n && memchr(b, 0, MIN(n, 8000))) {
        snprintf(err, en, "This is not a document that Writer can read.");
        r = -1;
    } else if (ext_in(path, "html htm xhtml")) {
        size_t m;
        char *u = to_utf8(b, n, NULL, "text/html", &m);
        html_into(d, u, m);
        free(u);
    } else if (ext_in(path, "md markdown")) doc_markdown(d, b);
    else {
        (void)x;
        const char *s = b;
        if (n > 2 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3;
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
    }
    doc_dir = NULL;
    free(b);
    if (!r) rd_ready(d);
    return r;
}

int doc_save(struct rdoc *d, const char *path, char *err, int en) {
    int r;
    if (ext_in(path, "pdf")) r = doc_pdf(d, path);
    else if (ext_in(path, "html htm")) r = html_save(d, path);
    else if (ext_in(path, "md markdown")) r = md_save(d, path);
    else if (ext_in(path, "txt text")) {
        char *t = rd_text(d, false);
        struct str o = { 0 };
        put(&o, t, -1);
        put(&o, "\n", 1);
        r = write_file(path, o.b, o.n);
        free(o.b);
        free(t);
    } else r = docx_save(d, path);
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

// header and footer of a page whose corner is at x,y
void doc_band(struct canvas *c, struct rdoc *d, int page, float x, float y, float z) {
    if (d->ph <= 0 || (d->skip_first && !page)) return;
    for (int f = 0; f < 2; f++) {
        const char *s = f ? d->foot : d->head;
        if (!*s) continue;
        char t[3][400] = { "", "", "" };
        int k = 0;
        size_t n = 0;
        time_t now = time(NULL);
        struct tm m;
        localtime_r(&now, &m);
        char day[32];
        strftime(day, sizeof(day), "%d %B %Y", &m);
        while (*s) {
            char num[16];
            const char *w = NULL;
            int l = 1;
            if (*s == '|') {
                if (k < 2) {
                    k++;
                    n = 0;
                }
                s++;
                continue;
            }
            if (!strncmp(s, "{pages}", 7)) {
                snprintf(num, sizeof(num), "%d", d->npages);
                w = num;
                l = 7;
            } else if (!strncmp(s, "{page}", 6)) {
                snprintf(num, sizeof(num), "%d", page + 1);
                w = num;
                l = 6;
            } else if (!strncmp(s, "{title}", 7)) {
                w = title_of(d);
                l = 7;
            } else if (!strncmp(s, "{date}", 6)) {
                w = day;
                l = 6;
            }
            if (w) n += snprintf(t[k] + n, sizeof(t[k]) - n, "%s", w);
            else if (n + 1 < sizeof(t[k])) {
                t[k][n++] = *s;
                t[k][n] = 0;
            }
            n = MIN(n, sizeof(t[k]) - 1);
            s += l;
        }
        float h = 14, ty = f ? d->ph - d->mb / 2 - h / 2 : d->mt / 2 - h / 2;
        struct rect r = R(x + d->ml * z, y + ty * z, (d->pw - d->ml - d->mr) * z, h * z);
        int face = rd_face(d, &(struct cattr){ .font = d->st[0].c.font });
        static const int A[] = { A_LEFT, A_CENTER, A_RIGHT };
        for (int i = 0; i < 3; i++)
            if (*t[i]) text_in(c, r, A[i], face, 9 * z, t[i], RGB(0x667085));
    }
}
