// SPDX-License-Identifier: GPL-3.0-or-later
// Reads OpenDocument presentations (odp) and drawings (odg); odp.c writes them.
//
// How something looks is said by a chain of styles: the one of the object and its parents, for texts also those of the
// span, the paragraph and the level of the outline. struct chain keeps them in order, what counts most comes first.
// Automatic styles of pages and of master pages may have the same names, so it matters who asks.
#include "convert.h"
#include "deck.h"
#include "odf.h"
#include "pdfdoc.h"

struct sty {
    const char *name;
    const struct xn *n;
    int next;
    char fam;
    u8 where;  // 0 automatic, for pages; 1 automatic, for master pages; 2 with a name
};

struct chain {
    const struct xn *v[40];
    int n;
};

struct look {
    char font[48];
    float size;
    int fl;
    color col, hi;  // col 0: whatever can be read
    bool caps;
};

struct plook {
    float left, right, first, before, after, line, tabs;
    int align;
    u16 tab[RD_TABS];
};

// the styles of an object; outline: the name of the styles of its levels without the number
struct base {
    struct chain text, own, up;
    char outline[120];
};

struct lay {  // which layout a master page became, for pages with these places
    const struct xn *m;
    char type[12];
    bool plain;
};

struct rd {
    struct zipf *z;
    struct deck *d;
    struct sty *st;
    int nst, cst, hash[1024];
    bool master;
    struct {
        const char *href;
        struct pict *p;
    } *pic;
    int npic;
    const struct xn *body;
    const char **page;  // their names
    int npage, at;
    u32 uid0;
    struct lay *lay;
    int nlay;
    struct slide *s;  // where objects go
    const struct layout *l;
    color ink, paper;
    int group, depth, nbody;
    const char *href;  // of a link around objects
    long left;
};

#define GP "graphic-properties"
#define TP "text-properties"
#define PP "paragraph-properties"
static bool IS(const char *a, const char *b) { return a && b && !strcmp(a, b); }

// ---- styles -------------------------------------------------------------------------------------------
static u32 slot(char fam, const char *s) {
    u32 h = 5381 + fam;
    while (*s) h = h * 33 + (u8)*s++;
    return h & 1023;
}

static void sty_add(struct rd *r, char fam, const char *name, const struct xn *n, int where) {
    if (!name) return;
    if (r->nst == r->cst) r->st = realloc(r->st, (r->cst = r->cst * 2 + 256) * sizeof(*r->st));
    int *h = &r->hash[slot(fam, name)];
    r->st[r->nst++] = (struct sty){ name, n, *h, fam, where };
    *h = r->nst;
}

static const struct sty *sty_find(const struct rd *r, char fam, const char *name) {
    const struct sty *far = NULL;
    for (int i = name ? r->hash[slot(fam, name)] : 0; i; i = r->st[i - 1].next) {
        const struct sty *s = &r->st[i - 1];
        if (s->fam != fam || strcmp(s->name, name)) continue;
        if (s->where == r->master) return s;
        if (s->where == 2) far = s;
    }
    return far;
}

static const struct xn *sty_of(const struct rd *r, char fam, const char *name) {
    const struct sty *s = sty_find(r, fam, name);
    return s ? s->n : NULL;
}

static void styles_in(struct rd *r, const struct xn *box, int where) {
    static const struct {
        const char *name;
        char fam;
    } F[] = { { "graphic", 'g' }, { "presentation", 'r' }, { "paragraph", 'p' }, { "text", 't' },
        { "drawing-page", 'd' }, { "table-cell", 'c' }, { "table-column", 'o' }, { "table-row", 'w' } },
      E[] = { { "list-style", 'l' }, { "gradient", 'G' }, { "fill-image", 'I' }, { "marker", 'M' },
          { "stroke-dash", 'S' }, { "hatch", 'H' }, { "opacity", 'O' }, { "page-layout", 'L' },
          { "table-template", 'T' }, { "font-face", 'f' } };
    for (const struct xn *k = box ? box->kid : NULL; k; k = k->next) {
        if (!k->name) continue;
        bool plain = !strcmp(k->name, "default-style");
        if (plain || !strcmp(k->name, "style")) {
            for (int i = 0; i < LEN(F); i++)
                if (IS(xa(k, "family"), F[i].name)) sty_add(r, F[i].fam, plain ? "" : xa(k, "name"), k, where);
        } else
            for (int i = 0; i < LEN(E); i++)
                if (!strcmp(k->name, E[i].name))
                    sty_add(r, E[i].fam, xa(k, "name") ? xa(k, "name") : xa(k, "style-name"), k, where);
    }
}

static void chain_add(
    const struct rd *r, struct chain *c, const char *fams, const char *name) {  // a style and its parents
    for (int i = 0; name && i < 20 && c->n < LEN(c->v); i++) {
        const struct xn *s = NULL;
        for (const char *f = fams; *f && !s; f++) s = sty_of(r, *f, name);
        if (!s) return;
        c->v[c->n++] = s;
        name = xa(s, "parent-style-name");
    }
}

static void chain_join(struct chain *c, const struct chain *more) {
    for (int i = 0; i < more->n && c->n < LEN(c->v); i++) c->v[c->n++] = more->v[i];
}

static const char *at(const struct chain *c, const char *props, const char *name) {
    for (int i = 0; i < c->n; i++) {
        const char *v = xa(xk(c->v[i], props), name);
        if (v) return v;
    }
    return NULL;
}

static double len_at(const struct chain *c, const char *props, const char *name, double other) {
    return odf_len(at(c, props, name), other);
}

static double part(const char *v, double other) {  // "40%"
    char *e;
    double d = v ? strtod(v, &e) : 0;
    return !v || e == v || !isfinite(d) ? other : *e == '%' ? d / 100 : d;
}

static color hex(const char *v) {  // 0: none
    if (!v || *v != '#' || strlen(v) != 7) return 0;
    char *e;
    u32 c = strtoul(v + 1, &e, 16);
    return *e ? 0 : RGB(c);
}

static void base_of(const struct rd *r, const struct xn *n, struct base *b) {
    memset(b, 0, sizeof(*b));
    const char *name = xa(n, "style-name"), *fams = xa(n, "class") ? "rg" : "gr";
    chain_add(r, &b->text, "p", xa(n, "text-style-name"));
    const struct sty *s = sty_find(r, fams[0], name);
    if (!s) s = sty_find(r, fams[1], name);
    if (!s) return;
    if (s->where < 2) {
        b->own.v[b->own.n++] = s->n;
        name = xa(s->n, "parent-style-name");
    }
    chain_add(r, &b->up, "rg", name);
    const char *e = name ? strstr(name, "-outline") : NULL;
    if (e && isdigit((u8)e[8]) && !e[9]) snprintf(b->outline, sizeof(b->outline), "%.*s", (int)(e + 8 - name), name);
}

static struct chain whole(const struct base *b) {
    struct chain c = b->own;
    chain_join(&c, &b->up);
    return c;
}

// ---- what texts look like -----------------------------------------------------------------------------
static void font_of(const struct rd *r, const char *family, const char *name, char *o) {
    const struct xn *f = !family && name ? sty_of(r, 'f', name) : NULL;
    if (f && xa(f, "font-family")) family = xa(f, "font-family");
    if (!family) family = name;
    while (*family == '\'' || *family == '"' || *family == ' ') family++;
    snprintf(o, 48, "%.*s", (int)strcspn(family, "'\",;"), family);
}

static struct look look_in(const struct rd *r, const struct chain *c, float size) {
    enum {
        G_FONT = 1,
        G_SIZE = 2,
        G_BOLD = 4,
        G_ITALIC = 8,
        G_UNDER = 16,
        G_STRIKE = 32,
        G_COL = 64,
        G_HI = 128,
        G_POS = 256,
        G_CAPS = 512
    };
    struct look o = { .size = size };
    float share = 1;
    int got = 0;
    const struct xn *last = sty_of(r, 'g', "");
    for (int i = 0; i <= c->n; i++) {
        const struct xn *t = xk(i < c->n ? c->v[i] : last, TP);
        const char *v, *w;
        if (!t) continue;
#define GET(bit, name) (!(got & bit) && (v = xa(t, name)) && (got |= bit))
        v = xa(t, "font-family"), w = xa(t, "font-name");
        if (!(got & G_FONT) && ((v && *v) || (w && *w))) {
            font_of(r, v && *v ? v : NULL, w, o.font);
            got |= G_FONT;
        }
        if (!(got & G_SIZE) && (v = xa(t, "font-size"))) {
            if (strchr(v, '%')) share *= clampf(part(v, 1), 0.05f, 20);
            else o.size = clampf(odf_len(v, size), 1, 800), got |= G_SIZE;
        }
        if (GET(G_BOLD, "font-weight") && (!strcmp(v, "bold") || atoi(v) >= 600)) o.fl |= C_BOLD;
        if (GET(G_ITALIC, "font-style") && strcmp(v, "normal")) o.fl |= C_ITALIC;
        if (GET(G_UNDER, "text-underline-style") && strcmp(v, "none")) o.fl |= C_UNDER;
        if (GET(G_STRIKE, "text-line-through-style") && strcmp(v, "none")) o.fl |= C_STRIKE;
        if (!(got & G_COL)) {
            if (IS(xa(t, "use-window-font-color"), "true")) got |= G_COL;
            else if ((v = xa(t, "color"))) o.col = hex(v), got |= G_COL;
        }
        if (GET(G_HI, "background-color")) o.hi = hex(v);
        if (GET(G_POS, "text-position"))
            o.fl |= !strncmp(v, "super", 5) || atof(v) > 0 ? C_SUPER : !strncmp(v, "sub", 3) || atof(v) < 0 ? C_SUB : 0;
        if (GET(G_CAPS, "text-transform")) o.caps = !strcmp(v, "uppercase");
#undef GET
    }
    o.size = clampf(o.size * share, 1, 400);
    if (!*o.font) strcpy(o.font, "Inter");
    return o;
}

static struct plook para_look(const struct chain *c, const struct look *k) {  // k: its letters
    struct plook o = { .line = 1 };
    float size = k->size, high = pb_natural(k->font, rd_family(k->font)) / 1.2f;  // what 100 % is there, and here
    double all = len_at(c, PP, "margin", 0);
    o.left = clampf(len_at(c, PP, "margin-left", all), -2000, 2000);
    o.right = clampf(len_at(c, PP, "margin-right", all), 0, 2000);
    o.before = clampf(len_at(c, PP, "margin-top", all), 0, 600);
    o.after = clampf(len_at(c, PP, "margin-bottom", all), 0, 600);
    o.first = clampf(len_at(c, PP, "text-indent", 0), -2000, 2000);
    const char *v = at(c, PP, "text-align");
    o.align = IS(v, "center")            ? A_CENTER
        : IS(v, "end") || IS(v, "right") ? A_RIGHT
        : IS(v, "justify")               ? A_JUSTIFY
                                         : A_LEFT;
    v = at(c, PP, "line-height");
    o.line = high;
    if (v && strchr(v, '%')) o.line = clampf(part(v, 1) * high, 0.3f, 6);
    else if (v && odf_len(v, 0) > 0) o.line = clampf(odf_len(v, 0) / (size * 1.2f), 0.3f, 6);
    o.tabs = clampf(len_at(c, PP, "tab-stop-distance", 35.4f), 4, 400);
    for (int i = 0; i < c->n && !o.tab[0]; i++)
        for (const struct xn *q = xk(c->v[i], PP "/tab-stops/tab-stop"); q; q = xnext(q)) {
            float to = odf_len(xa(q, "position"), 0) + MAX(o.left, 0);
            v = xa(q, "type");
            if (to > 0 && to < 2000)
                tab_put(o.tab, to,
                    IS(v, "center")      ? TS_CENTER
                        : IS(v, "right") ? TS_RIGHT
                        : IS(v, "char")  ? TS_POINT
                                         : TS_LEFT,
                    TL_NONE);
        }
    return o;
}

static color readable(color paper) { return luma(paper) < 0.45f ? RGB(0xFFFFFF) : RGB(0); }

// ---- texts --------------------------------------------------------------------------------------------
static const char *link_of(struct rd *r, const char *href) {  // an address, "#uid" or NULL
    if (!href || !*href) return NULL;
    if (*href != '#') return strlen(href) < 500 ? href : NULL;
    char name[300];
    int n = 0;
    for (const char *c = href + 1; *c && n < 290; c++) {
        unsigned v;
        if (*c == '%' && isxdigit((u8)c[1]) && isxdigit((u8)c[2]) && sscanf(c + 1, "%2x", &v) == 1)
            name[n++] = v, c += 2;
        else name[n++] = *c;
    }
    name[n] = 0;
    for (int i = 0; i < r->npage; i++)
        if (IS(r->page[i], name)) return sfmt("#%u", r->uid0 + i);
    int k = 0;  // pages without a name of their own
    if ((sscanf(name, "page%d", &k) == 1 || sscanf(name, "Slide %d", &k) == 1) && k > 0 && k <= r->npage)
        return sfmt("#%u", r->uid0 + k - 1);
    r->d->lost |= PL_LINKS;
    return NULL;
}

struct flow {
    struct rdoc *t;
    const struct base *b;
    const struct pattr *cell;
    const char *list;  // the style of the lists around
    int level, start;  // how many; the number that is asked for
    bool fresh, first;
    color paper, mark;
};

static struct cattr letters_of(struct flow *f, const struct look *k) {  // with a real colour, words_in() looks after it
    return (struct cattr){ .size = lround(k->size * 2),
        .font = rd_font(f->t, k->font),
        .fl = k->fl,
        .col = k->col ? k->col : readable(f->paper),
        .hi = k->hi };
}

static void runs_in(struct rd *r, struct flow *f, struct para *p, const struct xn *n, const struct chain *c,
    const struct look *k, int link) {
    if (++r->depth > 80) {
        r->depth--;
        return;
    }
    struct cattr a = letters_of(f, k);
    if (link) a.link = link, a.col = f->t->lcol, a.fl |= C_UNDER;
    for (const struct xn *q = n->kid; q && r->left > 0; q = q->next) {
        const char *t = q->name;
        if (!t) {
            struct str s = { 0 };
            bool gap = !p->n || p->s[p->n - 1] == ' ' || p->s[p->n - 1] == '\v';
            for (const char *e = q->text; *e;) {
                u32 u;
                int m = utf8_get(e, &u);
                if (m < 1) break;
                e += m;
                bool w = u == ' ' || u == '\n' || u == '\t' || u == '\r';
                if ((w && gap) || (u < 32 && !w)) continue;
                char b[8];
                if (w) put(&s, " ", 1);
                else put(&s, b, utf8_put(b, k->caps ? upper_cp(u) : u));
                gap = w;
            }
            if (s.n) rp_add(p, s.b, s.n, a), r->left -= s.n;
            free(s.b);
        } else if (!strcmp(t, "span")) {
            struct chain d = { 0 };
            chain_add(r, &d, "t", xa(q, "style-name"));
            if (d.n) {
                chain_join(&d, c);
                struct look l = look_in(r, &d, k->size);
                runs_in(r, f, p, q, &d, &l, link);
            } else runs_in(r, f, p, q, c, k, link);
        } else if (!strcmp(t, "a")) {
            const char *u = link_of(r, xa(q, "href"));
            runs_in(r, f, p, q, c, k, u ? rd_link(f->t, u) : link);
        } else if (!strcmp(t, "s")) {
            for (int i = CLAMP((int)xnum(q, "c", 1), 1, 200); i > 0; i--) rp_add(p, " ", 1, a);
        } else if (!strcmp(t, "tab")) rp_add(p, "\t", 1, a);
        else if (!strcmp(t, "line-break")) rp_add(p, "\v", 1, a);
        else if (!strcmp(t, "page-number") && !r->master) {
            char b[16];
            rp_add(p, b, sprintf(b, "%d", r->at + 1), a);
        } else if (!strcmp(t, "ruby")) {
            const struct xn *e = xk(q, "ruby-base");
            if (e) runs_in(r, f, p, e, c, k, link);
        } else if (!strcmp(t, "annotation")) r->d->lost |= PL_COMMENTS;
        else if (strcmp(t, "note") && strcmp(t, "annotation-end") && strncmp(t, "bookmark", 8) && strcmp(t, "frame"))
            runs_in(r, f, p, q, c, k, link);  // a field
    }
    r->depth--;
}

static const struct xn *level_of(const struct rd *r, const struct chain *c, const char *list, int lv) {
    const struct xn *s = list && *list ? sty_of(r, 'l', list) : NULL;
    for (int i = 0; !s && i < c->n; i++) {
        s = xk(c->v[i], GP "/list-style");
        const char *n = s ? NULL : xa(c->v[i], "list-style-name");
        if (n && *n) s = sty_of(r, 'l', n);
    }
    for (const struct xn *l = s ? s->kid : NULL; l; l = l->next)
        if (l->name && !strncmp(l->name, "list-level-style-", 17) && (int)xnum(l, "level", 0) == lv + 1) return l;
    return NULL;
}

static u8 mark_of(const struct xn *l, int lv, struct pattr *a) {  // what stands in front: a->list and the rest
    a->list = a->mark = a->checked = 0;
    if (!l) return a->list = LS_BULLET;
    if (!strcmp(l->name, "list-level-style-number")) {
        const char *f = xa(l, "num-format"), *b = xa(l, "num-prefix"), *e = xa(l, "num-suffix");
        if (!f || !*f) return 0;
        a->mark = list_mark(xnum(l, "display-levels", 1) > 1 ? NK_ALL : list_letter_kind(f),
            e && strchr(e, ')')       ? b && strchr(b, '(') ? NE_BOTH : NE_PAREN
                : e && strchr(e, '.') ? NE_DOT
                                      : NE_NONE,
            lv, false);
        return a->list = LS_NUMBER;
    }
    const char *c = xa(l, "bullet-char");
    if (!strcmp(l->name, "list-level-style-bullet")) {
        if (!c || !*c || !strcmp(c, " ")) return 0;
        int m = list_sign_of(c, lv);
        a->checked = m == -2;
        a->mark = MAX(m, 0);
        return a->list = m < 0 ? LS_CHECK : LS_BULLET;
    }
    return a->list = LS_BULLET;
}

// where the text of a level starts, and its first line compared with that
static void level_place(const struct xn *l, int lv, float *left, float *first) {
    const struct xn *g = xk(l, "list-level-properties"), *e = xk(g, "list-level-label-alignment");
    if (!l) *left += 22 * (lv + 1), *first -= 22;
    else if (e && IS(xa(g, "list-level-position-and-space-mode"), "label-alignment"))
        *left = odf_len(xa(e, "margin-left"), 0), *first = odf_len(xa(e, "text-indent"), 0);
    else {
        float w = odf_len(xa(g, "min-label-width"), 0);
        *left += odf_len(xa(g, "space-before"), 0) + w;
        *first -= w;
    }
    *left = clampf(*left, 0, 2000);
    *first = clampf(*first, -2000, 2000);
}

static struct chain para_chain(const struct rd *r, const struct base *b, const char *style, int lv) {
    struct chain c = { 0 };
    chain_add(r, &c, "p", style);
    chain_join(&c, &b->text);
    chain_join(&c, &b->own);
    if (*b->outline && lv) chain_add(r, &c, "r", sfmt("%s%d", b->outline, MIN(lv, 8) + 1));
    chain_join(&c, &b->up);
    return c;
}

static void para_in(struct rd *r, struct flow *f, const struct xn *n) {
    int lv = f->level ? MIN(f->level - 1, 8) : 0;
    struct chain c = para_chain(r, f->b, xa(n, "style-name"), lv);
    struct look k = look_in(r, &c, 18);
    struct plook q = para_look(&c, &k);
    struct para *p = rp_new(f->t, 0);
    struct pattr *a = &p->a;
    if (f->cell) *a = *f->cell;
    else a->before = q.before, a->after = q.after;
    a->align = q.align;
    a->right = q.right;
    a->line = q.line;
    memcpy(a->tab, q.tab, sizeof(a->tab));
    float left = MAX(q.left, 0), first = q.first;
    const struct xn *l = f->level ? level_of(r, &c, f->list, lv) : NULL;
    if (f->level) {
        level_place(l, lv, &left, &first);
        if (f->first && !IS(xa(n, "enable-numbering"), "false")) mark_of(l, lv, a);
    }
    if (a->list) {
        a->level = lv;
        if (first < 0 && f->t->step <= 0) f->t->step = clampf(-first, 8, 90);
        a->left = first < 0 ? left : left + first + 14;  // the rest of it when the step is known
        if (a->list == LS_NUMBER)
            a->start = CLAMP(f->start > 0 ? f->start : f->fresh ? (int)xnum(l, "start-value", 0) : 0, 0, 60000);
        const char *own = xa(xk(l, TP), "use-window-font-color");
        if (!f->mark && !IS(own, "true")) f->mark = hex(xa(xk(l, TP), "color"));
        f->fresh = false;
    } else {
        a->left = left;
        a->first = MAX(first, -left);
    }
    f->first = false;
    f->start = 0;
    p->r[0].a = letters_of(f, &k);
    runs_in(r, f, p, n, &c, &k, 0);
    if (!p->n) {  // how an empty paragraph looks is said by an empty span
        const struct xn *e = xk(n, "span");
        struct chain d = { 0 };
        chain_add(r, &d, "t", xa(e, "style-name"));
        chain_join(&d, &c);
        k = look_in(r, &d, k.size);
        p->r[0].a = letters_of(f, &k);
    }
    r->left -= 8;
    rd_push(f->t, p);
}

static void flow_in(struct rd *r, struct flow *f, const struct xn *n) {
    if (!n || ++r->depth > 60) {
        r->depth -= n != NULL;
        return;
    }
    for (const struct xn *k = n->kid; k && r->left > 0; k = k->next) {
        if (!k->name) continue;
        if (!strcmp(k->name, "p") || !strcmp(k->name, "h")) para_in(r, f, k);
        else if (!strcmp(k->name, "list")) {
            struct flow in = *f;
            const char *s = xa(k, "style-name");
            if (s && sty_of(r, 'l', s)) in.list = s;
            in.level++;
            in.fresh = !IS(xa(k, "continue-numbering"), "true");
            for (const struct xn *e = k->kid; e; e = e->next) {
                if (!e->name) continue;
                in.start = xnum(e, "start-value", 0);
                in.first = strcmp(e->name, "list-header") != 0;
                flow_in(r, &in, e);
            }
            f->mark = in.mark;
        } else if (!strcmp(k->name, "section")) flow_in(r, f, k);
    }
    r->depth--;
}

static bool any_text(const struct rdoc *t) {
    for (int i = 0; i < t->np; i++)
        if (t->p[i]->n) return true;
    return false;
}

static void numbers_tidy(struct rdoc *t) {  // no number is asked for that comes anyway
    int n = 0;
    for (int i = 0; i < t->np; i++) n += t->p[i]->a.start > 0;
    for (int i = 0; i < t->np && n < 60; i++) {
        struct para *p = t->p[i];
        int want = p->a.start;
        if (!want) continue;
        p->a.start = 0;
        rd_number(t);
        if (p->num != want) p->a.start = want;
    }
}

static void colours_tidy(
    struct rdoc *t, color ink) {  // what is not the usual colour; ink 0: the one of the first letters
    for (int i = 0; i < t->np && !ink; i++)
        for (int k = 0; k < t->p[i]->nr && !ink; k++)
            if (t->p[i]->r[k].n && !t->p[i]->r[k].a.link) ink = t->p[i]->r[k].a.col;
    if (ink) t->ink = ink;
    for (int i = 0; i < t->np; i++)
        for (int k = 0; k < t->p[i]->nr; k++)
            if (t->p[i]->r[k].a.col == t->ink) t->p[i]->r[k].a.col = 0;
    if (t->st[0].c.col == t->ink) t->st[0].c.col = 0;
    if (t->mark == t->ink) t->mark = 0;
}

static struct rdoc *words_in(
    struct rd *r, const struct xn *box, const struct base *b, color ink, color paper, bool levels) {
    struct chain c = para_chain(r, b, NULL, 0);
    struct look k = look_in(r, &c, 18);
    struct plook q = para_look(&c, &k);
    struct rdoc *t = box_text(k.font, k.size, k.fl, k.col ? k.col : readable(paper), q.align, q.after, q.line);
    struct flow f = { .t = t, .b = b, .paper = paper };
    struct pattr *a = &t->st[0].p;
    t->ink = ink ? ink : t->st[0].c.col;
    t->lcol = r->d->dz->link;
    t->step = 0;
    t->tabs = q.tabs;
    a->before = q.before;
    a->right = q.right;
    float left = MAX(q.left, 0), first = q.first;
    if (*b->outline) {
        const struct xn *l = level_of(r, &c, NULL, 0);
        if (l && mark_of(l, 0, a)) {
            level_place(l, 0, &left, &first);
            if (first < 0) t->step = clampf(-first, 8, 90);
            f.mark = IS(xa(xk(l, TP), "use-window-font-color"), "true") ? 0 : hex(xa(xk(l, TP), "color"));
        }
    }
    if (levels)
        for (int i = 0; i < 9; i++) {
            struct chain e = para_chain(r, b, NULL, i);
            t->lsize[i] = lround(look_in(r, &e, k.size).size * 2);
        }
    rp_free(t->p[0]);
    t->np = 0;
    flow_in(r, &f, box);
    if (!t->np) {
        struct para *p = rp_new(t, 0);
        rd_push(t, p);
    }
    if (t->step <= 0) t->step = 22;
    a->left = a->list ? left - t->step : left;
    a->first = a->list ? 0 : MAX(first, -left);
    for (int i = 0; i < t->np; i++) {
        struct pattr *e = &t->p[i]->a;
        if (e->list) e->left -= t->step * (e->level + 1);
        if (fabsf(e->left) < 0.05f) e->left = 0;
    }
    if (fabsf(a->left) < 0.05f) a->left = 0;
    t->mark = f.mark;
    numbers_tidy(t);
    colours_tidy(t, ink);
    rd_ready(t);
    return t;
}

// ---- how things are filled and drawn -------------------------------------------------------------------
static struct pict *pic_at(struct rd *r, const char *href) {
    if (!href) return NULL;
    if (!strncmp(href, "./", 2)) href += 2;
    for (int i = 0; i < r->npic; i++)
        if (!strcmp(r->pic[i].href, href)) {
            if (r->pic[i].p) r->pic[i].p->ref++;
            return r->pic[i].p;
        }
    size_t n = 0;
    char *b = zip_get(r->z, href, &n), x[8];
    const char *e = strrchr(href, '.');
    snprintf(x, sizeof(x), "%s", e ? e + 1 : "");
    for (char *c = x; *c; c++) *c = isalnum((u8)*c) ? tolower((u8)*c) : 'x';
    if (!strcmp(x, "jpeg")) strcpy(x, "jpg");
    if (b && n > 8 && !memcmp(b, "\x89PNG", 4)) strcpy(x, "png");  // whatever the name says
    if (b && n > 8 && !memcmp(b, "\xFF\xD8\xFF", 3)) strcpy(x, "jpg");
    struct pict *p = b && n ? pict_new(b, n, *x ? x : "png") : NULL;
    free(b);
    r->pic = realloc(r->pic, (r->npic + 1) * sizeof(*r->pic));
    r->pic[r->npic].href = href;
    r->pic[r->npic++].p = p;
    if (p) p->ref++;
    return p;
}

struct fl {
    bool set;
    color a, b;
    float dir;
    struct pict *pic;
};

static float angle_of(const char *v) {  // of a gradient, in degrees; without a unit these are tenths
    char *e;
    double d = v ? strtod(v, &e) : 0;
    if (!v || e == v || !isfinite(d)) return 0;
    return !strcmp(e, "deg") ? d : !strcmp(e, "grad") ? d * 0.9 : !strcmp(e, "rad") ? d * 180 / M_PI : d / 10;
}

static color dimmed(color c, const char *intensity) { return mix(c, RGB(0), 1 - clampf(part(intensity, 1), 0, 1)); }

static struct pict *tiled(struct pict *p, float w, float h, float tw, float th) {  // a small picture again and again
    int W, H;
    float k = MIN(1, 1600 / MAX(w, h));
    struct image *m = image_decode_most(p->data, p->n, 2e6f, &W, &H),
                 *o = m ? image_new(MAX(1, w * k), MAX(1, h * k)) : NULL;
    if (!o) {
        image_free(m);
        return p;
    }
    struct canvas c = image_canvas(o, k);
    for (float y = 0; y < h; y += th)
        for (float x = 0; x < w; x += tw) draw_image(&c, m, R(x, y, tw, th), 0, 1);
    image_free(m);
    size_t n = 0;
    u8 *b = png_of(o, &n);
    struct pict *q = b ? pict_new(b, n, "png") : NULL;
    free(b);
    if (!q) return p;
    pict_free(p);
    return q;
}

// w, h: of the thing that is filled; rot: how it is turned; shape: it has a colour unless something else is said
static struct fl fill_in(
    struct rd *r, const struct chain *c, const char *props, float w, float h, float rot, bool shape) {
    struct fl f = { 0 };
    const char *v = at(c, props, "fill"), *n;
    if (!v) v = shape ? "solid" : NULL;
    if (!v) return f;
    f.set = true;
    float op = clampf(part(at(c, props, "opacity"), 1), 0, 1);
    const struct xn *q = (n = at(c, props, "opacity-name")) && *n ? sty_of(r, 'O', n) : NULL;
    if (q) op = clampf((part(xa(q, "start"), 1) + part(xa(q, "end"), 1)) / 2, 0, 1);
    color one = hex(at(c, props, "fill-color"));
    if (!one) one = RGB(0x729FCF);
    if (!strcmp(v, "solid")) f.a = one;
    else if (!strcmp(v, "gradient") && (q = sty_of(r, 'G', at(c, props, "fill-gradient-name")))) {
        color a = hex(xa(q, "start-color")), b = hex(xa(q, "end-color"));
        f.a = dimmed(a ? a : one, xa(q, "start-intensity"));
        f.b = dimmed(b ? b : one, xa(q, "end-intensity"));
        float d = 90 - angle_of(xa(q, "angle")) - rot;
        if (IS(xa(q, "style"), "radial") || IS(xa(q, "style"), "ellipsoid") || IS(xa(q, "style"), "square") ||
            IS(xa(q, "style"), "rectangular"))
            d = 45;
        f.dir = fmodf(fmodf(d, 360) + 360, 360);
        if (f.a == f.b) f.b = 0;
    } else if (!strcmp(v, "hatch")) {
        q = sty_of(r, 'H', at(c, props, "fill-hatch-name"));
        color a = hex(xa(q, "color"));
        f.a = mix(IS(at(c, props, "fill-hatch-solid"), "true") ? one : r->paper, a ? a : RGB(0), 0.35f);
    } else if (!strcmp(v, "bitmap") && (q = sty_of(r, 'I', at(c, props, "fill-image-name")))) {
        f.pic = pic_at(r, xa(q, "href"));
        const char *how = at(c, props, "repeat");
        if (f.pic && (!how || !strcmp(how, "repeat")) && w > 0 && h > 0) {
            float k = 72 / pic_inch(f.pic), tw = len_at(c, props, "fill-image-width", 0),
                  th = len_at(c, props, "fill-image-height", 0);
            if (tw < 1) tw = f.pic->w * k;
            if (th < 1) th = f.pic->h * k;
            if (tw > 1 && th > 1 && (tw < w * 0.8f || th < h * 0.8f) && w / tw * h / th < 40000)
                f.pic = tiled(f.pic, w, h, tw, th);
        }
        if (!f.pic) f.a = one;
    }
    if (op < 1 && f.a) f.a = alpha(f.a, op), f.b = f.b ? alpha(f.b, op) : 0;
    return f;
}

static int marker(const char *n) {  // what the end of a line looks like, by its name
    static const struct {
        const char *w;
        u8 k;
    } M[] = { { "oval", AH_DOT }, { "circle", AH_DOT }, { "dot", AH_DOT }, { "diamond", AH_DIAMOND },
        { "square", AH_DIAMOND }, { "open", AH_OPEN }, { "line", AH_OPEN } };
    if (!n || !*n) return AH_NONE;
    for (int i = 0; i < LEN(M); i++)
        if (strcasestr(n, M[i].w)) return M[i].k;
    return AH_ARROW;
}

static void line_in(struct rd *r, const struct chain *c, struct obj *o, bool shape) {
    const char *v = at(c, GP, "stroke");
    o->line = 0;
    if (v ? !strcmp(v, "none") : !shape) return;
    color q = hex(at(c, GP, "stroke-color"));
    o->line = alpha(q ? q : RGB(0x3465A4), clampf(part(at(c, GP, "stroke-opacity"), 1), 0, 1));
    float w = len_at(c, GP, "stroke-width", 0);
    o->lw = w > 0.05f ? clampf(w, 0.1f, 400) : 0.75f;  // 0: as thin as possible
    if (IS(v, "dash")) {
        const struct xn *d = sty_of(r, 'S', at(c, GP, "stroke-dash"));
        const char *l1 = xa(d, "dots1-length"), *l2 = xa(d, "dots2-length");
        float a = l1 ? strchr(l1, '%') ? part(l1, 1) : odf_len(l1, 0) / o->lw : 0,
              b = l2 ? strchr(l2, '%') ? part(l2, 1) : odf_len(l2, 0) / o->lw : 0;
        int n1 = xnum(d, "dots1", 1), n2 = xnum(d, "dots2", 0);
        if (!n1) n1 = n2, n2 = 0, a = b;
        o->dash = !d ? DA_DASH : n2 > 0 && fabsf(a - b) > 0.5f ? DA_DASHDOT : a > 1.6f ? DA_DASH : DA_DOT;
    }
    if (o->kind == OB_LINE) o->head = marker(at(c, GP, "marker-start")), o->tail = marker(at(c, GP, "marker-end"));
}

static void area_in(const struct chain *c, struct obj *o, bool shape) {  // where the text lies
    double all = len_at(c, GP, "padding", -1);
    o->ml = clampf(len_at(c, GP, "padding-left", all >= 0 ? all : 7.087), 0, 2000);
    o->mr = clampf(len_at(c, GP, "padding-right", all >= 0 ? all : 7.087), 0, 2000);
    o->mt = clampf(len_at(c, GP, "padding-top", all >= 0 ? all : 3.543), 0, 2000);
    o->mb = clampf(len_at(c, GP, "padding-bottom", all >= 0 ? all : 3.543), 0, 2000);
    const char *v = at(c, GP, "textarea-vertical-align");
    o->va = IS(v, "middle") ? VA_M : IS(v, "bottom") ? VA_B : VA_T;
    if (shape) o->nowrap = IS(at(c, GP, "wrap-option"), "no-wrap");
    else
        o->nowrap =
            IS(at(c, GP, "auto-grow-width"), "true") || (c->n && IS(xa(xk(c->v[0], GP), "wrap-option"), "no-wrap"));
    o->fit = IS(at(c, GP, "fit-to-size"), "shrink-to-fit") || IS(at(c, GP, "shrink-to-fit"), "true") ? FIT_SHRINK
        : IS(at(c, GP, "auto-grow-height"), "false")                                                 ? FIT_NONE
                                                                                                     : FIT_GROW;
}

// As high as the text, if the file wants that. part: what of the height above and below the text does not belong to its
// area; or NULL
static void grown(const struct chain *c, struct obj *o, const float *part) {
    if (o->fit == FIT_GROW && o->t && any_text(o->t)) {
        float w = o->w, h = o->h, least = clampf(len_at(c, GP, "min-height", 0), 0, 4000);
        if (part) {
            text_place(o);
            least = (MAX(o->t->height, least) + o->mt + o->mb) / MAX(1 - part[0] - part[1], 0.1f) - o->mt - o->mb;
        }
        obj_grow(o, least);
        if (fabsf(o->h - h) > 0.8f || fabsf(o->w - w) > 0.8f) o->own = true;
    }
    if (part) o->mt += part[0] * o->h, o->mb += part[1] * o->h;
}

static void looks_in(struct rd *r, const struct chain *c, struct obj *o, bool shape) {
    struct fl f = fill_in(r, c, GP, o->w, o->h, o->rot, shape);
    o->fill = f.a, o->fill2 = f.b, o->gdir = f.dir;
    if (f.pic) pict_free(o->pic), o->pic = f.pic, o->op = clampf(part(at(c, GP, "opacity"), 1), 0, 1);
    line_in(r, c, o, shape);
    o->shadow = IS(at(c, GP, "shadow"), "visible");
}

// ---- places -------------------------------------------------------------------------------------------
static void matrix_add(double *m, const double *t) {  // t comes after m; x' = 0 x + 2 y + 4, y' = 1 x + 3 y + 5
    double o[6];
    for (int i = 0; i < 6; i += 2) {
        o[i] = t[0] * m[i] + t[2] * m[i + 1] + (i == 4 ? t[4] : 0);
        o[i + 1] = t[1] * m[i] + t[3] * m[i + 1] + (i == 4 ? t[5] : 0);
    }
    memcpy(m, o, sizeof(o));
}

static void transform(const char *s, double *m) {
    for (int k = 0; s && *s && k < 20; k++) {
        while (*s && !isalpha((u8)*s)) s++;
        const char *n = s;
        while (isalpha((u8)*s)) s++;
        int l = s - n, na = 0;
        double a[6] = { 0 };
        s += strcspn(s, "(");
        if (!*s) return;
        for (s++; *s && *s != ')' && na < 6;) {
            char *e;
            double v = odf_len(s, 0);
            strtod(s, &e);
            if (e == s) {
                s++;
                continue;
            }
            a[na++] = v;
            s = e;
            while (isalpha((u8)*s)) s++;
        }
        s += strcspn(s, ")");
        double c = cos(a[0]), i = sin(a[0]), t[6] = { 1, 0, 0, 1, 0, 0 };
#define NAME(x) (l == (int)strlen(x) && !strncmp(n, x, l))
        if (NAME("rotate")) t[0] = t[3] = c, t[1] = -i, t[2] = i;  // against the clock
        else if (NAME("translate")) t[4] = a[0], t[5] = a[1];
        else if (NAME("scale")) t[0] = a[0], t[3] = na > 1 ? a[1] : a[0];
        else if (NAME("skewX")) t[2] = tan(a[0]);
        else if (NAME("skewY")) t[1] = tan(a[0]);
        else if (NAME("matrix")) memcpy(t, a, sizeof(t));
#undef NAME
        matrix_add(m, t);
    }
}

static void spot_in(const struct xn *n, struct obj *o) {
    o->x = clampf(odf_len(xa(n, "x"), 0), -30000, 30000);
    o->y = clampf(odf_len(xa(n, "y"), 0), -30000, 30000);
    o->w = clampf(odf_len(xa(n, "width"), 0), 0, 30000);
    o->h = clampf(odf_len(xa(n, "height"), 0), 0, 30000);
    const char *t = xa(n, "transform");
    if (!t) return;
    double m[6] = { 1, 0, 0, 1, o->x, o->y }, x1, y1, x2, y2;
    transform(t, m);
    x1 = m[0] * o->w, y1 = m[1] * o->w, x2 = m[2] * o->h, y2 = m[3] * o->h;
    float cx = clampf(m[4] + (x1 + x2) / 2, -30000, 30000), cy = clampf(m[5] + (y1 + y2) / 2, -30000, 30000);
    double turn = o->w > 0.01f ? atan2(y1, x1) : atan2(-x2, y2);
    if (o->w > 0.01f) o->w = clampf(hypot(x1, y1), 0, 30000);
    if (o->h > 0.01f) o->h = clampf(hypot(x2, y2), 0, 30000);
    o->rot = fmod(turn * 180 / M_PI + 360, 360);
    if (o->rot < 0.02f || o->rot > 359.98f) o->rot = 0;
    o->x = cx - o->w / 2;
    o->y = cy - o->h / 2;
}

static void point_in(const struct xn *n, float *x, float *y) {  // of a line that has a transform
    double m[6] = { 1, 0, 0, 1, 0, 0 };
    if (!xa(n, "transform")) return;
    transform(xa(n, "transform"), m);
    double a = m[0] * *x + m[2] * *y + m[4], b = m[1] * *x + m[3] * *y + m[5];
    *x = clampf(a, -30000, 30000), *y = clampf(b, -30000, 30000);
}

// ---- outlines with formulas ---------------------------------------------------------------------------
struct calc {
    double mod[40], box[4], view[2], size[2];  // box: x y w h of the view, a stretched one is larger than the view of
                                               // the file; size: of the shape in 1/100 mm
    double ref[2];
    int nmod;
    struct {
        const char *name, *f;
        double v;
        u8 state;
    } eq[500];
    int neq, depth;
    bool stroke, fill;
};

static double expr(struct calc *k, const char **s);

static double equation(struct calc *k, const char *n, int l) {
    int i = l > 1 ? atoi(n + 1) : -1;
    if (i < 0 || i >= k->neq || strncmp(k->eq[i].name, n, l) || k->eq[i].name[l])
        for (i = 0; i < k->neq && (strncmp(k->eq[i].name, n, l) || k->eq[i].name[l]);) i++;
    if (i >= k->neq || k->eq[i].state == 1) return 0;
    if (k->eq[i].state == 2) return k->eq[i].v;
    if (k->depth > 200) return 0;
    k->eq[i].state = 1;
    k->depth++;
    const char *s = k->eq[i].f;
    double v = expr(k, &s);
    k->depth--;
    k->eq[i].state = 2;
    return k->eq[i].v = isfinite(v) ? v : 0;
}

static double atom(struct calc *k, const char **s) {
    while (**s == ' ' || **s == ',') ++*s;
    if (++k->depth > 300) {
        k->depth--;
        return 0;
    }
    double v = 0;
    const char *a = *s;
    if (*a == '-') ++*s, v = -atom(k, s);
    else if (*a == '+') ++*s, v = atom(k, s);
    else if (*a == '(') {
        ++*s;
        v = expr(k, s);
        while (**s == ' ') ++*s;
        if (**s == ')') ++*s;
    } else if (*a == '$') {
        int i = strtol(a + 1, (char **)s, 10);
        v = i >= 0 && i < k->nmod ? k->mod[i] : 0;
    } else if (*a == '?') {
        ++*s;
        a = *s;
        while (isalnum((u8) * *s) || **s == '_') ++*s;
        v = equation(k, a, *s - a);
    } else if (isdigit((u8)*a) || *a == '.') v = strtod(a, (char **)s);
    else if (isalpha((u8)*a)) {
        while (isalnum((u8) * *s)) ++*s;
        int l = *s - a;
        while (**s == ' ') ++*s;
#define W(x) (l == (int)strlen(x) && !strncmp(a, x, l))
        if (**s == '(') {
            double p[3] = { 0 };
            ++*s;
            for (int i = 0; i < 3; i++) {
                p[i] = expr(k, s);
                while (**s == ' ') ++*s;
                if (**s != ',') break;
                ++*s;
            }
            if (**s == ')') ++*s;
            v = W("abs")     ? fabs(p[0])
                : W("sqrt")  ? p[0] > 0 ? sqrt(p[0]) : 0
                : W("sin")   ? sin(p[0])
                : W("cos")   ? cos(p[0])
                : W("tan")   ? tan(p[0])
                : W("atan")  ? atan(p[0])
                : W("atan2") ? atan2(p[0], p[1])
                : W("min")   ? MIN(p[0], p[1])
                : W("max")   ? MAX(p[0], p[1])
                : W("if")    ? p[0] > 0 ? p[1] : p[2]
                             : 0;
        } else
            v = W("pi")          ? M_PI
                : W("left")      ? k->box[0]
                : W("top")       ? k->box[1]
                : W("right")     ? k->box[0] + k->box[2]
                : W("bottom")    ? k->box[1] + k->box[3]
                : W("width")     ? k->box[2]
                : W("height")    ? k->box[3]
                : W("logwidth")  ? k->size[0]
                : W("logheight") ? k->size[1]
                : W("xstretch")  ? k->ref[0]
                : W("ystretch")  ? k->ref[1]
                : W("hasstroke") ? k->stroke
                : W("hasfill")   ? k->fill
                                 : 0;
#undef W
    } else if (*a) ++*s;
    k->depth--;
    return v;
}

static double term(struct calc *k, const char **s) {
    double v = atom(k, s);
    for (;;) {
        while (**s == ' ') ++*s;
        char c = **s;
        if (c != '*' && c != '/') return v;
        ++*s;
        double w = atom(k, s);
        v = c == '*' ? v * w : w ? v / w : 0;
    }
}

static double expr(struct calc *k, const char **s) {
    double v = term(k, s);
    for (;;) {
        while (**s == ' ') ++*s;
        char c = **s;
        if (c != '+' && c != '-') return v;
        ++*s;
        double w = term(k, s);
        v = c == '+' ? v + w : v - w;
    }
}

static bool number(struct calc *k, const char **s, double *v,
    int axis) {  // the next one in a path or a list; false: there is none; axis: 0 x, 1 y, 2 a length
    while (**s == ' ' || **s == ',' || **s == '\n' || **s == '\t') ++*s;
    if (!strchr("?$-+.0123456789", **s) || !**s) return false;
    bool plain = isdigit((u8) * *s);
    *v = atom(k, s);
    if (!isfinite(*v)) *v = 0;
    if (plain && axis < 2 && *v == k->view[axis])
        *v = k->box[2 + axis];  // the right or lower edge moves when the view is stretched
    return true;
}

struct piece {  // a part of an outline that is painted at once
    struct gpath *g;
    bool fill, line;
    float shade;  // lighter 0..1, darker -1..0
};

struct pen {
    struct calc *k;
    struct gpath *g;
    double x, y, sx, sy;
};

static void pen_to(struct pen *p, char op, const double *q) {
    float c[6];
    const double *b = p->k->box;
    int n = op == 'C' ? 6 : 2;
    for (int i = 0; i < n; i++) c[i] = clampf((q[i] - b[i & 1]) / b[2 + (i & 1)], -200, 200);
    path_add(p->g, op, c);
    p->x = q[n - 2], p->y = q[n - 1];
    if (op == 'M') p->sx = p->x, p->sy = p->y;
}

static void pen_arc(
    struct pen *p, double cx, double cy, double rx, double ry, double from, double by, bool move) {  // clockwise
    double q[6] = { cx + rx * cos(from), cy + ry * sin(from) };
    if (move || !p->g->n) pen_to(p, 'M', q);
    else if (fabs(q[0] - p->x) > 1e-3 || fabs(q[1] - p->y) > 1e-3) pen_to(p, 'L', q);
    int m = ceil(fabs(by) / (M_PI / 2) - 1e-6);
    double st = m ? by / m : 0, f = 4.0 / 3 * tan(st / 4);
    for (int i = 0; i < m && i < 40; i++) {
        double a = from + i * st, b = a + st;
        q[0] = cx + rx * (cos(a) - f * sin(a)), q[1] = cy + ry * (sin(a) + f * cos(a));
        q[2] = cx + rx * (cos(b) + f * sin(b)), q[3] = cy + ry * (sin(b) - f * cos(b));
        q[4] = cx + rx * cos(b), q[5] = cy + ry * sin(b);
        pen_to(p, 'C', q);
    }
}

static int path_in(struct calc *k, const char *s, struct piece *o, int most) {
    struct pen p = { .k = k, .g = path_new() };
    struct piece now = { .fill = true, .line = true };
    int n = 0;
    char op = 0;
#define END                                                 \
    do {                                                    \
        if (p.g->n && n < most) {                           \
            now.g = p.g;                                    \
            o[n++] = now;                                   \
            p.g = path_new();                               \
        }                                                   \
        now = (struct piece){ .fill = true, .line = true }; \
    } while (0)
    for (int guard = 0; *s && guard < 20000; guard++) {
        while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t') s++;
        if (isalpha((u8)*s)) {
            op = *s++;
            switch (op) {
            case 'Z':
                if (p.g->n) path_add(p.g, 'Z', NULL), p.x = p.sx, p.y = p.sy;
                break;
            case 'N': END; break;
            case 'F': now.fill = false; break;
            case 'S': now.line = false; break;
            case 'H': now.shade = -0.4f; break;
            case 'I': now.shade = -0.2f; break;
            case 'J': now.shade = 0.4f; break;
            case 'K': now.shade = 0.2f; break;
            }
            continue;
        }
        static const struct {
            char op;
            u8 n;
        } A[] = { { 'M', 2 }, { 'L', 2 }, { 'C', 6 }, { 'Q', 4 }, { 'T', 6 }, { 'U', 6 }, { 'A', 8 }, { 'B', 8 },
            { 'W', 8 }, { 'V', 8 }, { 'X', 2 }, { 'Y', 2 }, { 'G', 4 } };
        int na = 0;
        for (int i = 0; i < LEN(A); i++)
            if (A[i].op == op) na = A[i].n;
        double q[8] = { 0 };
        int got = 0;
        while (got < MAX(na, 1) &&
            number(k, &s, &q[got], op == 'G' || ((op == 'T' || op == 'U') && got > 1) ? 2 : got & 1))
            got++;
        if (!got) {
            if (*s) s++;
            continue;
        }
        if (got < na || !na) continue;
        double c[6];
        switch (op) {
        case 'M': pen_to(&p, 'M', q); break;
        case 'L': pen_to(&p, p.g->n ? 'L' : 'M', q); break;
        case 'C': pen_to(&p, 'C', q); break;
        case 'Q':
            c[0] = (p.x + 2 * q[0]) / 3, c[1] = (p.y + 2 * q[1]) / 3, c[2] = (q[2] + 2 * q[0]) / 3,
            c[3] = (q[3] + 2 * q[1]) / 3, c[4] = q[2], c[5] = q[3];
            pen_to(&p, 'C', c);
            break;
        case 'X':
        case 'Y':  // a quarter of an ellipse; the next one starts in the other direction
            c[4] = q[0], c[5] = q[1];
            if (op == 'X')
                c[0] = p.x + (q[0] - p.x) * 0.5523, c[1] = p.y, c[2] = q[0], c[3] = q[1] - (q[1] - p.y) * 0.5523;
            else c[0] = p.x, c[1] = p.y + (q[1] - p.y) * 0.5523, c[2] = q[0] - (q[0] - p.x) * 0.5523, c[3] = q[1];
            pen_to(&p, 'C', c);
            op = op == 'X' ? 'Y' : 'X';
            break;
        case 'T':
        case 'U': {
            double by = q[5] - q[4];
            while (by < 0) by += 360;
            pen_arc(&p, q[0], q[1], q[2], q[3], q[4] * M_PI / 180, MIN(by, 360) * M_PI / 180, op == 'U');
            break;
        }
        case 'A':
        case 'B':
        case 'W':
        case 'V': {
            double cx = (q[0] + q[2]) / 2, cy = (q[1] + q[3]) / 2, rx = fabs(q[2] - q[0]) / 2,
                   ry = fabs(q[3] - q[1]) / 2;
            if (rx <= 0 || ry <= 0) break;
            double a = atan2((q[5] - cy) / ry, (q[4] - cx) / rx), b = atan2((q[7] - cy) / ry, (q[6] - cx) / rx),
                   by = b - a;
            bool clock = op == 'W' || op == 'V';
            if (clock && by <= 1e-9) by += 2 * M_PI;
            if (!clock && by >= -1e-9) by -= 2 * M_PI;
            pen_arc(&p, cx, cy, rx, ry, a, by, op == 'B' || op == 'V');
            break;
        }
        case 'G':
            if (q[0] > 0 && q[1] > 0) {
                double a = q[2] * M_PI / 180, t = atan2(q[0] * sin(a), q[1] * cos(a));
                pen_arc(&p, p.x - q[0] * cos(t), p.y - q[1] * sin(t), q[0], q[1], t,
                    clampf(q[3], -360, 360) * M_PI / 180, false);
            }
            break;
        }
    }
    END;
#undef END
    path_free(p.g);
    return n;
}

static bool same_path(const struct gpath *a, const struct gpath *b) {
    if (a->n != b->n || a->nc != b->nc || memcmp(a->op, b->op, a->n)) return false;
    for (int i = 0; i < a->nc; i++)
        if (fabsf(a->xy[i] - b->xy[i]) > 0.001f) return false;
    return true;
}

static void obj_put(struct rd *r, struct obj *o) {
    o->grp = r->group;
    if (r->href && !*o->link) {
        const char *u = link_of(r, r->href);
        if (u) snprintf(o->link, sizeof(o->link), "%s", u);
    }
    obj_add(r->s, o);
}

// The shapes that everybody has get our own ones, which can be changed; all others are drawn as the file says.
static bool known(struct obj *o, const char *t, const struct calc *k) {
    static const struct {
        const char *n;
        u8 sh;
    } N[] = { { "rectangle", SH_RECT }, { "mso-spt202", SH_RECT }, { "round-rectangle", SH_ROUND },
        { "ellipse", SH_ELLIPSE }, { "isosceles-triangle", SH_TRIANGLE }, { "right-triangle", SH_RTRI },
        { "diamond", SH_DIAMOND }, { "right-arrow", SH_RIGHT }, { "left-arrow", SH_LEFT }, { "up-arrow", SH_UP },
        { "down-arrow", SH_DOWN }, { "can", SH_CAN }, { "cube", SH_CUBE } };
    if (!strncmp(t, "ooxml-", 6)) {
        for (int i = 0; i < SH_PATH; i++)
            if (!strcmp(SHAPES[i].preset, t + 6)) {
                shape_preset(o, t + 6, k->mod, k->nmod);
                return true;
            }
        return false;
    }
    int i = 0;
    while (i < LEN(N) && strcmp(N[i].n, t)) i++;
    if (i == LEN(N)) return false;
    o->shape = N[i].sh;
    memcpy(o->adj, SHAPES[o->shape].a, sizeof(o->adj));
    float ss = MAX(MIN(o->w, o->h), 0.01f), a = k->nmod ? k->mod[0] / 21600 : -1,
          b = k->nmod > 1 ? k->mod[1] / 21600 : -1;
    if (a < 0) return true;
    switch (o->shape) {
    case SH_ROUND:
    case SH_CUBE: o->adj[0] = clampf(a, 0, o->shape == SH_ROUND ? 0.5f : 1); break;
    case SH_TRIANGLE: o->adj[0] = clampf(a, 0, 1); break;
    case SH_CAN: o->adj[0] = clampf(a * o->h / ss, 0, 1); break;
    default:
        if (b < 0) break;
        o->adj[0] = clampf(1 - 2 * b, 0, 1);
        o->adj[1] = o->shape == SH_RIGHT ? (1 - a) * o->w / ss
            : o->shape == SH_LEFT        ? a * o->w / ss
            : o->shape == SH_UP          ? a * o->h / ss
                                         : (1 - a) * o->h / ss;
    }
    return true;
}

// Parts of some shapes are lighter or darker, but only LibreOffice itself knows that: how many colours, then
// their brightness from -8 to 7.
static u32 tints(const char *t) {
    static const struct {
        const char *n;
        u32 c;
    } T[] = { { "can", 0x20400000 }, { "cube", 0x302e0000 }, { "quad-bevel", 0x502ad400 }, { "paper", 0x20d00000 },
        { "smiley", 0x20d00000 }, { "mso-spt102", 0x20d00000 }, { "mso-spt103", 0x20d00000 },
        { "mso-spt104", 0x20d00000 }, { "mso-spt105", 0x20d00000 }, { "mso-spt53", 0x30dd0000 },
        { "mso-spt54", 0x30ee0000 }, { "mso-spt107", 0x30dd0000 }, { "mso-spt108", 0x30ee0000 },
        { "vertical-scroll", 0x30ee0000 }, { "horizontal-scroll", 0x30ee0000 }, { "mso-spt189", 0x502ad400 },
        { "mso-spt190", 0x702ad4ad }, { "mso-spt192", 0x702ad4a5 }, { "mso-spt198", 0x702ad4da } };
    if (!t) return 0;
    for (int i = 0; i < LEN(T); i++)
        if (!strcmp(t, T[i].n)) return T[i].c;
    int k = 0;
    return !strncmp(t, "col-", 4)                               ? strtoul(t + 4, NULL, 16)
        : sscanf(t, "mso-spt%d", &k) == 1 && k > 188 && k < 201 ? 0x602ad4a0
                                                                : 0;
}

static void geometry_in(struct rd *r, const struct xn *g, struct obj *o, struct obj **more, int *nmore, float *part) {
    struct calc *k = calloc(1, sizeof(*k));
    const char *t = xa(g, "type"), *s = xa(g, "viewBox");
    k->size[0] = MAX(o->w, 0.01f) * 35.27778, k->size[1] = MAX(o->h, 0.01f) * 35.27778;
    k->stroke = o->line != 0, k->fill = o->fill || o->pic;
    if (!s || sscanf(s, "%lf%*[ ,]%lf%*[ ,]%lf%*[ ,]%lf", &k->box[0], &k->box[1], &k->box[2], &k->box[3]) != 4 ||
        k->box[2] <= 0 || k->box[3] <= 0)
        k->box[0] = k->box[1] = 0, k->box[2] = k->size[0], k->box[3] = k->size[1];
    for (int i = 0; i < 2; i++) {  // the coordinates keep their proportions when the shape gets longer or higher
        const char *w = xa(g, i ? "path-stretchpoint-y" : "path-stretchpoint-x");
        k->view[i] = k->box[2 + i];
        k->ref[i] = w ? atof(w) : 0;
        if (w && k->size[i] > k->size[!i]) k->box[2 + i] *= k->size[i] / k->size[!i];
    }
    for (s = xa(g, "modifiers"); s && *s && k->nmod < LEN(k->mod);) {
        char *e;
        double v = strtod(s, &e);
        if (e == s) s++;
        else k->mod[k->nmod++] = isfinite(v) ? v : 0, s = e;
    }
    for (const struct xn *e = xk(g, "equation"); e && k->neq < LEN(k->eq); e = xnext(e))
        if (xa(e, "name") && xa(e, "formula")) k->eq[k->neq].name = xa(e, "name"), k->eq[k->neq++].f = xa(e, "formula");
    o->mx = IS(xa(g, "mirror-horizontal"), "true");
    o->my = IS(xa(g, "mirror-vertical"), "true");
    if (o->mx != o->my) o->rot = o->rot ? 360 - o->rot : 0;  // it is mirrored after it was turned
    if (o->pic &&
        (!t ||
            (strcmp(t, "ooxml-roundRect") && strcmp(t, "ooxml-ellipse") && strcmp(t, "round-rectangle") &&
                strcmp(t, "ellipse"))))
        t = "rectangle";  // pictures have no other forms
    if (t && known(o, t, k)) {
        free(k);
        return;
    }
    s = xa(g, "enhanced-path");
    const char *best = NULL;  // the one that LibreOffice adds can say more
    for (int i = 0; i + 1 < g->nat; i += 2)
        if (!strcmp(g->at[i], "enhanced-path")) best = g->at[i + 1];
    struct piece p[24];
    int n = path_in(k, best ? best : s ? s : "", p, LEN(p)), m = 0;
    u32 tint = tints(t);
    for (int i = 0, f = 0; i < n && tint; i++)
        if (p[i].fill && !p[i].shade)
            p[i].shade = (int)(tint << ((1 + MIN(f, (int)(tint >> 28) - 1)) * 4)) / (12.5f * (1 << 28)), f++;
    for (int i = 0; i < n; i++) {  // a line around something that was filled before
        bool gone = !p[i].fill && !p[i].line;
        if (m && !p[i].fill && !p[m - 1].line && p[m - 1].fill && same_path(p[m - 1].g, p[i].g))
            p[m - 1].line = gone = true;
        if (!p[i].fill && !k->stroke) gone = true;
        if (!p[i].line && !k->fill) gone = true;
        if (gone) path_free(p[i].g);
        else p[m++] = p[i];
    }
    if (!m) {  // nobody knows it
        o->shape = SH_RECT;
        o->fill = o->fill2 = o->line = 0;
    } else {
        color fill = o->fill, fill2 = o->fill2, line = o->line;
        if (m == 1 && t && !strncmp(t, "ooxml-", 6))
            shape_preset(o, t + 6, k->mod, k->nmod);  // its name, for other programs
        for (int i = 0; i < m; i++) {                 // the last one has the text, it is on top
            struct obj *q = i + 1 < m ? obj_new(OB_BOX) : o;
            if (q != o) {
                q->x = o->x, q->y = o->y, q->w = o->w, q->h = o->h, q->rot = o->rot, q->mx = o->mx, q->my = o->my;
                q->lw = o->lw, q->dash = o->dash, q->gdir = o->gdir, q->shadow = o->shadow && !i;
                memcpy(q->link, o->link, sizeof(q->link));
            }
            path_free(q->path);
            q->path = p[i].g;
            q->shape = SH_PATH;
            q->fill = !p[i].fill ? 0
                : p[i].shade < 0 ? mix(fill, alpha(RGB(0), (fill >> 24) / 255.0f), -p[i].shade)
                                 : mix(fill, alpha(RGB(0xFFFFFF), (fill >> 24) / 255.0f), p[i].shade);
            q->fill2 = p[i].fill ? fill2 : 0;
            q->line = p[i].line ? line : 0;
            if (q != o) more[(*nmore)++] = q;
        }
        if (m > 1) o->shadow = false;
    }
    double a[4];
    int na = 0;
    for (s = xa(g, "text-areas"); s && na < 4 && number(k, &s, &a[na], na & 1);) na++;
    if (na == 4) {
        float x = o->w / k->box[2], y = o->h / k->box[3], l = MAX(0, (a[0] - k->box[0]) * x),
              q = MAX(0, (k->box[0] + k->box[2] - a[2]) * x);
        bool other = o->mx != o->my;
        if (l + q < o->w) o->ml += other ? q : l, o->mr += other ? l : q;
        l = MAX(0, (a[1] - k->box[1]) * y), q = MAX(0, (k->box[1] + k->box[3] - a[3]) * y);
        if (l + q < o->h) part[0] = l / o->h, part[1] = q / o->h;
    }
    free(k);
}

// ---- objects ------------------------------------------------------------------------------------------
static void names_in(struct rd *r, const struct xn *n, struct obj *o) {
    if (xa(n, "name")) snprintf(o->name, sizeof(o->name), "%s", xa(n, "name"));
    struct str s = { 0 };
    xtext(xk(n, "desc"), &s);
    if (!s.n) xtext(xk(n, "title"), &s);
    if (s.n) snprintf(o->alt, sizeof(o->alt), "%s", s.b);
    free(s.b);
    for (const struct xn *e = xk(n, "event-listeners/event-listener"); e && !*o->link; e = xnext(e)) {
        static const char *const J[][2] = { { "next-page", "#next" }, { "previous-page", "#prev" },
            { "first-page", "#first" }, { "last-page", "#last" } };
        const char *a = xa(e, "action"), *u = NULL;
        for (int i = 0; i < 4; i++)
            if (IS(a, J[i][0])) u = J[i][1];
        if (!u) u = link_of(r, xa(e, "href"));
        if (u) snprintf(o->link, sizeof(o->link), "%s", u);
        else if (a && strcmp(a, "none")) r->d->lost |= PL_LINKS;
    }
}

static color under(struct rd *r, const struct obj *o) {  // what lies behind the text of an object
    color c = o->fill2 ? mix(o->fill, o->fill2, 0.5f) : o->fill;
    return (c >> 24) > 100 ? c : r->paper;
}

static void group_begin(struct rd *r, int *was) {
    *was = r->group;
    if (!r->group) r->group = ++r->d->grps;
}

static void group_end(struct rd *r, int was, int from) {
    if (!was && r->s->n < from + 2)
        for (int i = from; i < r->s->n; i++) r->s->o[i]->grp = 0;
    r->group = was;
}

static void upright(
    const struct chain *c, struct obj *o) {  // text that runs from top to bottom: the box lies on its side
    const char *v = at(c, GP, "writing-mode");
    if (!v) v = at(c, PP, "writing-mode");
    bool up = IS(v, "bt-lr");
    if (!v || (strncmp(v, "tb", 2) && !up)) return;
    float cx = o->x + o->w / 2, cy = o->y + o->h / 2, w = o->w;
    o->w = o->h, o->h = w;
    o->x = cx - o->w / 2, o->y = cy - o->h / 2;
    o->rot = fmodf(o->rot + (up ? 270 : 90), 360);
}

static void art(struct obj *o) {  // letters as large as the shape, in its colour
    struct rdoc *t = o->t;
    int size = CLAMP((int)(o->h / MAX(t->np, 1) / 1.25f * 2), 8, 400);
    color c = o->fill ? o->fill | 0xFF000000 : o->line ? o->line : t->ink;
    t->ink = c;
    t->st[0].p.align = A_CENTER;
    for (int i = 0; i < t->np; i++) {
        t->p[i]->a.align = A_CENTER;
        t->p[i]->a.before = t->p[i]->a.after = 0;
        for (int k = 0; k < t->p[i]->nr; k++) t->p[i]->r[k].a.size = size, t->p[i]->r[k].a.col = 0;
    }
    o->ml = o->mr = o->mt = o->mb = 0;
    o->shape = SH_RECT;
    path_free(o->path);
    o->path = NULL;
    o->fill = o->fill2 = o->line = 0;
    o->va = VA_M;
    o->fit = FIT_SHRINK;
    t->stale = true;
    t->rev++;
}

static void shape_in(struct rd *r, const struct xn *n, const char *t) {
    struct base b;
    base_of(r, n, &b);
    struct chain c = whole(&b);
    struct obj *o = obj_new(OB_BOX), *more[24];
    int nmore = 0, was = 0, from = r->s->n;
    float share[2] = { 0 };
    names_in(r, n, o);
    spot_in(n, o);
    looks_in(r, &c, o, true);
    area_in(&c, o, true);
    const struct xn *g = xk(n, "enhanced-geometry");
    if (!strcmp(t, "ellipse") || !strcmp(t, "circle")) {
        const char *k = xa(n, "kind");
        o->shape = SH_ELLIPSE;
        if (k && strcmp(k, "full")) {  // from the right, against the clock
            o->shape = !strcmp(k, "arc") ? SH_ARC : SH_PIE;
            o->adj[0] = fmodf(720 - (float)xnum(n, "end-angle", 0), 360);
            o->adj[1] = fmodf(720 - (float)xnum(n, "start-angle", 0), 360);
            if (o->shape == SH_ARC) o->fill = o->fill2 = 0;
            if (!strcmp(k, "cut")) {
                struct calc *v = calloc(1, sizeof(*v));
                struct piece p;
                v->box[2] = v->box[3] = 2;
                if (path_in(v, sfmt("U 1 1 1 1 %g %g Z N", o->adj[0], o->adj[1]), &p, 1))
                    o->shape = SH_PATH, o->path = p.g;
                free(v);
            }
        }
    } else if (g) geometry_in(r, g, o, more, &nmore, share);
    float q = odf_len(xa(n, "corner-radius"), 0);
    if (q > 0 && !g) o->shape = SH_ROUND, o->adj[0] = clampf(q / MAX(MIN(o->w, o->h), 0.01f), 0, 0.5f);
    struct rdoc *x = words_in(r, n, &b, 0, under(r, o), false);
    bool words = any_text(x);
    if (o->shape == SH_RECT || o->shape == SH_ROUND) upright(&c, o);
    if (!o->fill && !o->line && !o->pic && !words && !nmore) {
        rd_free(x);
        obj_free(o);
        return;
    }
    if (nmore || (o->pic && words)) group_begin(r, &was);
    if (o->pic && words) {  // a picture below the text
        struct obj *p = obj_copy(o);
        p->kind = OB_PIC;
        p->shadow = o->shadow;
        *p->link = 0;
        pict_free(o->pic);
        o->pic = NULL;
        o->fill = o->fill2 = o->line = 0;
        o->shadow = false;
        obj_put(r, p);
    } else if (o->pic) o->kind = OB_PIC, o->fill = o->fill2 = 0;
    if (o->kind == OB_PIC) rd_free(x);
    else o->t = x;
    if (g || !strcmp(t, "caption")) grown(&c, o, share);
    else if (o->fit == FIT_GROW) o->fit = FIT_NONE;
    if (IS(xa(g, "text-path"), "true")) art(o);
    for (int i = 0; i < nmore; i++) {
        more[i]->x = o->x, more[i]->y = o->y, more[i]->w = o->w, more[i]->h = o->h;
        obj_put(r, more[i]);
    }
    obj_put(r, o);
    if (!strcmp(t, "caption") && xa(n, "caption-point-x")) {  // the line to the thing it talks about
        float px = odf_len(xa(n, "caption-point-x"), 0), py = odf_len(xa(n, "caption-point-y"), 0), w = o->w, h = o->h;
        bool side = px < 0 || px > w;
        struct obj *q = obj_new(OB_LINE);
        line_in(r, &c, q, true);
        line_set(q,
            (float[]){ o->x + (side ? px < 0 ? 0 : w : w / 2),
                o->y +
                    (side ? h / 2
                            : py < 0 ? 0
                                     : h),
                o->x + clampf(px, -9999, 9999), o->y + clampf(py, -9999, 9999) });
        if (nmore || !q->line) obj_free(q);
        else {
            r->s->o[r->s->n - 1]->grp = 0;
            group_begin(r, &was);
            r->s->o[r->s->n - 1]->grp = r->group;
            obj_put(r, q);
        }
    }
    if (r->s->n > from + 1) group_end(r, was, from);
}

static void segments_in(
    struct rd *r, struct obj *o, const float *xy, int n) {  // a line with corners: pieces that belong together
    int was, from = r->s->n;
    if (n > 2) group_begin(r, &was);
    for (int i = 0; i + 1 < n; i++) {
        struct obj *q = i + 2 < n ? obj_copy(o) : o;
        q->shape = LN_LINE;
        if (i) q->head = AH_NONE;
        if (i + 2 < n) q->tail = AH_NONE;
        line_set(q, xy + i * 2);
        obj_put(r, q);
    }
    if (n > 2) group_end(r, was, from);
}

struct trace {  // a path of the file in its own measures
    float x, y, w, h;
    struct gpath *g;
};

static void trace_add(void *arg, char op, const float *xy) {
    struct trace *t = arg;
    float p[6];
    for (int i = 0; i < (op == 'C' ? 6 : op == 'Z' ? 0 : 2); i++)
        p[i] = clampf(i & 1 ? (xy[i] - t->y) / t->h : (xy[i] - t->x) / t->w, -100, 100);
    path_add(t->g, op, p);
}

static struct gpath *trace_in(const char *d, float x, float y, float w, float h) {
    struct trace t = { x, y, w > 0 ? w : 1, h > 0 ? h : 1, path_new() };
    p_record(trace_add, &t);
    p_svg(d, 0, 0, 1);
    p_record(NULL, NULL);
    return t.g;
}

struct bends {  // the corners of a connector in points
    float p[24];
    int n;
    bool curve;
};

static void bend_add(void *arg, char op, const float *xy) {
    struct bends *b = arg;
    b->curve |= op == 'C';
    if (op == 'Z' || b->n > 11) return;
    if (b->n && op == 'M') b->curve = true;  // several lines: something else
    b->p[b->n * 2] = clampf(xy[0] / 35.27778f, -30000, 30000);
    b->p[b->n++ * 2 + 1] = clampf(xy[1] / 35.27778f, -30000, 30000);
}

static void wire_text(struct rd *r, const struct xn *n, const struct base *b, const float *p, int m, int from,
    bool along) {  // words in the middle of a line, or along it
    struct rdoc *t = words_in(r, n, b, 0, r->paper, false);
    int k = (m - 1) / 2;
    const float *q = p + k * 2;
    float x = (q[0] + q[2]) / 2, y = (q[1] + q[3]) / 2, l = hypotf(q[2] - q[0], q[3] - q[1]);
    if (!any_text(t)) {
        rd_free(t);
        return;
    }
    if (m & 1) x = q[2], y = q[3], l = 60;
    struct obj *o = obj_new(OB_BOX);
    o->t = t;
    o->ml = o->mr = o->mt = o->mb = 1;
    o->fit = FIT_GROW;
    o->nowrap = true;
    o->va = along ? VA_B : VA_M;
    for (int i = 0; i < t->np; i++) t->p[i]->a.align = A_CENTER;
    t->st[0].p.align = A_CENTER;
    o->w = MAX(l, 20), o->h = 12;
    float ox = 0, oy = along ? -o->h / 2 - 2 : 0;
    if (along) {
        o->rot = fmodf(atan2f(q[3] - q[1], q[2] - q[0]) * 180 / (float)M_PI + 360, 360);
        if (o->rot > 90 && o->rot < 270) o->rot = fmodf(o->rot + 180, 360);
        turn_xy(o->rot, &ox, &oy);
    }
    o->x = x - o->w / 2 + ox, o->y = y - o->h / 2 + oy;
    obj_grow(o, 0);
    if (!r->group) {  // it belongs to the line
        int g = r->s->n > from && r->s->o[from]->grp ? r->s->o[from]->grp : ++r->d->grps;
        for (int i = from; i < r->s->n; i++) r->s->o[i]->grp = g;
        obj_put(r, o);
        o->grp = g;
    } else obj_put(r, o);
}

static void wire_in(struct rd *r, const struct xn *n, const char *t) {
    struct base b;
    base_of(r, n, &b);
    struct chain c = whole(&b);
    struct obj *o = obj_new(OB_LINE);
    o->lw = 0.75f;
    names_in(r, n, o);
    line_in(r, &c, o, true);
    o->shadow = IS(at(&c, GP, "shadow"), "visible");
    if (!strcmp(t, "measure")) {
        if (!o->head) o->head = AH_ARROW;
        if (!o->tail) o->tail = AH_ARROW;
    }
    float p[4];
    static const char *const N[] = { "x1", "y1", "x2", "y2" };
    for (int i = 0; i < 4; i++) p[i] = clampf(odf_len(xa(n, N[i]), 0), -30000, 30000);
    point_in(n, &p[0], &p[1]);
    point_in(n, &p[2], &p[3]);
    if (!o->line) {
        obj_free(o);
        return;
    }
    const char *k = xa(n, "type"), *d = xa(n, "d");
    int from = r->s->n;
    o->shape = LN_LINE;
    if (!strcmp(t, "connector") && !IS(k, "line")) {
        struct bends g = { 0 };  // in 1/100 mm
        if (d) {
            p_record(bend_add, &g);
            p_svg(d, 0, 0, 1);
            p_record(NULL, NULL);
        }
        if (!g.curve && g.n > 1 && g.n < 12) {
            const float *q = g.p;
            int m = g.n;
            if (m == 2) {
                line_set(o, q);
                obj_put(r, o);
                wire_text(r, n, &b, q, 2, from, false);
                return;
            }
            bool usual = m == 4 && fabsf(q[1] - q[3]) < 0.3f && fabsf(q[2] - q[4]) < 0.3f &&
                fabsf(q[5] - q[7]) < 0.3f && fabsf(q[2] - (q[0] + q[6]) / 2) < 1;
            if (!usual) {
                segments_in(r, o, q, m);
                wire_text(r, n, &b, q, m, from, false);
                return;
            }
        }
        o->shape = IS(k, "curve") ? LN_CURVE : LN_ELBOW;
    }
    line_set(o, p);
    obj_put(r, o);
    wire_text(r, n, &b, p, 2, from, !strcmp(t, "measure"));
}

static void path_shape_in(struct rd *r, const struct xn *n, const char *t) {  // polygons, open lines, paths
    struct base b;
    base_of(r, n, &b);
    struct chain c = whole(&b);
    struct obj *o = obj_new(OB_BOX);
    names_in(r, n, o);
    spot_in(n, o);
    looks_in(r, &c, o, true);
    area_in(&c, o, true);
    float v[4] = { 0, 0, 0, 0 };
    const char *s = xa(n, "viewBox");
    if (s) sscanf(s, "%f%*[ ,]%f%*[ ,]%f%*[ ,]%f", &v[0], &v[1], &v[2], &v[3]);
    if (!strcmp(t, "path")) o->path = trace_in(xa(n, "d") ? xa(n, "d") : "", v[0], v[1], v[2], v[3]);
    else if (!strcmp(t, "regular-polygon")) {
        int k = CLAMP((int)xnum(n, "corners", 5), 3, 60);
        bool star = IS(xa(n, "concave"), "true");
        float in = star ? 1 - clampf(part(xa(n, "sharpness"), 0.5), 0, 1) : 1;
        o->path = path_new();
        for (int i = 0; i < k * (star ? 2 : 1); i++) {
            float a = -M_PI / 2 + i * 2 * M_PI / (k * (star ? 2 : 1)), q = star && i & 1 ? in / 2 : 0.5f;
            path_add(o->path, i ? 'L' : 'M', (float[]){ 0.5f + cosf(a) * q, 0.5f + sinf(a) * q });
        }
        path_add(o->path, 'Z', NULL);
    } else {
        o->path = path_new();
        int k = 0;
        for (s = xa(n, "points"); s && *s;) {
            char *e;
            float x = strtof(s, &e);
            if (e == s) {
                s++;
                continue;
            }
            s = e + strspn(e, " ,\t\n");
            float y = strtof(s, &e);
            if (e == s) break;
            s = e;
            path_add(o->path, k++ ? 'L' : 'M',
                (float[]){ v[2] > 0 ? (x - v[0]) / v[2] : 0, v[3] > 0 ? (y - v[1]) / v[3] : 0 });
        }
        if (!strcmp(t, "polygon")) path_add(o->path, 'Z', NULL);
    }
    o->shape = SH_PATH;
    struct gpath *g = o->path;
    if (!g->n) {
        obj_free(o);
        return;
    }
    if (!memchr(g->op, 'Z', g->n)) {  // open: a line
        o->fill = o->fill2 = 0;
        struct obj ends = { .kind = OB_LINE };
        line_in(r, &c, &ends, true);
        if ((ends.head || ends.tail) && !memchr(g->op, 'C', g->n) && !memchr(g->op + 1, 'M', g->n - 1) && g->n > 1 &&
            g->n < 12 && !o->rot) {
            float q[24];
            for (int i = 0; i < g->n; i++)
                q[i * 2] = o->x + g->xy[i * 2] * o->w, q[i * 2 + 1] = o->y + g->xy[i * 2 + 1] * o->h;
            int m = g->n;
            struct obj *w = obj_new(OB_LINE);
            line_in(r, &c, w, true);
            w->shadow = o->shadow;
            snprintf(w->name, sizeof(w->name), "%s", o->name);
            obj_free(o);
            segments_in(r, w, q, m);
            return;
        }
    }
    if (o->pic) {  // the outline counts more
        o->fill = RGB(0x9AA3B2);
        pict_free(o->pic);
        o->pic = NULL;
        r->d->lost |= PL_DRAWINGS;
    }
    if (!o->fill && !o->line) {
        obj_free(o);
        return;
    }
    o->t = words_in(r, n, &b, 0, under(r, o), false);
    if (o->fit == FIT_GROW) o->fit = FIT_NONE;
    obj_put(r, o);
}

static color border_in(const struct chain *c, bool *set) {  // of a cell
    static const char *const B[] = { "border-bottom", "border-right", "border-left", "border-top", "border" },
                             *const P[] = { "table-cell-properties", PP, GP };
    for (int p = 0; p < 3; p++)
        for (int i = 0; i < 5; i++) {
            const char *v = at(c, P[p], B[i]);
            if (!v) continue;
            *set = true;
            if (!strcmp(v, "none") || (*v == '0' && !strtod(v, NULL))) continue;
            color k = hex(strchr(v, '#') ? sfmt("%.7s", strchr(v, '#')) : NULL);
            return k ? k : RGB(0);
        }
    return 0;
}

struct tab {
    const struct xn *cols[32];
    int down[32], span[32];
    color shade[32];
    int row, rows, tops;
    const struct xn *tpl, *n;
    bool lines, pad;
};

static void row_in(struct rd *r, const struct xn *tr, struct tab *w, struct obj *o, u32 id, bool head) {
    struct rdoc *d = o->t;
    struct chain rc = { 0 };
    chain_add(r, &rc, "w", xa(tr, "style-name"));
    float h = clampf(
        len_at(&rc, "table-row-properties", "row-height", len_at(&rc, "table-row-properties", "min-row-height", 1)), 1,
        4000);
    int ncol = rd_table(d, id)->ncol, col = 0;
    bool first = IS(xa(w->n, "use-first-row-styles"), "true"), last = IS(xa(w->n, "use-last-row-styles"), "true");
    head |= first && !w->row;
    for (const struct xn *tc = tr->kid; tc && col < ncol; tc = tc->next) {
        if (!tc->name || (strcmp(tc->name, "table-cell") && strcmp(tc->name, "covered-table-cell"))) continue;
        bool cov = *tc->name == 'c';
        for (int rep = CLAMP((int)xnum(tc, "number-columns-repeated", 1), 1, 32); rep > 0 && col < ncol; rep--, col++) {
            struct pattr a = { .tbl = id, .row = w->row, .col = col, .span = 1, .head = head, .before = h };
            if (cov) {
                if (w->down[col] < 1) continue;  // belongs to the cell on the left
                w->down[col]--;
                a.vjoin = 1;
                a.span = w->span[col];
                a.shade = w->shade[col];
                struct para *p = rp_new(d, 0);
                p->a = a;
                rd_push(d, p);
                continue;
            }
            a.span = CLAMP((int)xnum(tc, "number-columns-spanned", 1), 1, ncol - col);
            w->down[col] = CLAMP((int)xnum(tc, "number-rows-spanned", 1), 1, 5000) - 1;
            w->span[col] = a.span;
            struct base b = { 0 };
            const char *own = xa(tc, "style-name");
            if (!own) own = xa(tr, "default-cell-style-name");
            if (!own) own = xa(w->cols[col], "default-cell-style-name");
            chain_add(r, &b.own, "c", own);
            // then what the design of the table says about the place
            const char *T[] = { first && !w->row ? "first-row" : NULL,
                last && w->row == w->rows - 1 ? "last-row" : NULL,
                !col && IS(xa(w->n, "use-first-column-styles"), "true") ? "first-column" : NULL,
                col + a.span == ncol && IS(xa(w->n, "use-last-column-styles"), "true") ? "last-column" : NULL,
                IS(xa(w->n, "use-banding-rows-styles"), "true") ? (w->row - first) & 1 ? "odd-rows" : "even-rows"
                                                                : NULL,
                IS(xa(w->n, "use-banding-columns-styles"), "true") ? col & 1 ? "odd-columns" : "even-columns" : NULL,
                "body" };
            for (int i = 0; i < LEN(T); i++)
                if (T[i]) chain_add(r, &b.up, "c", xa(xk(w->tpl, T[i]), "style-name"));
            struct chain c = whole(&b);
            struct fl f = fill_in(r, &c, GP, 0, 0, 0, false);
            pict_free(f.pic);
            a.shade = f.set ? f.a : hex(at(&c, "table-cell-properties", "background-color"));
            w->shade[col] = a.shade;
            struct rtable *g = rd_table(d, id);
            bool set = false;
            color line = border_in(&c, &set);
            if (line) g->lines = true, g->grid = line;
            const char *pad = at(&c, GP, "padding-top"), *va = at(&c, GP, "textarea-vertical-align");
            if (!pad) pad = at(&c, "table-cell-properties", "padding-top");
            if (!va) va = at(&c, "table-cell-properties", "vertical-align");
            if (pad && !w->pad) {
                g->pad = clampf(odf_len(pad, 3.6), 0, 40);
                pad = at(&c, GP, "padding-left");
                if (!pad) pad = at(&c, "table-cell-properties", "padding-left");
                g->side = clampf(odf_len(pad, 7.2), 0, 60);
                w->pad = true;
            }
            a.va = IS(va, "middle") ? VC_MIDDLE : IS(va, "bottom") ? VC_BOTTOM : VC_TOP;
            w->tops += !a.va;
            int was = d->np;
            struct flow fl = { .t = d, .b = &b, .cell = &a, .paper = (a.shade >> 24) > 100 ? a.shade : r->paper };
            flow_in(r, &fl, tc);
            if (d->np == was) {
                struct para *p = rp_new(d, 0);
                p->a = a;
                rd_push(d, p);
            }
            for (int i = was; i < d->np; i++) {
                struct pattr *e = &d->p[i]->a;
                if (i > was) e->before = 0;
                if (e->list) e->left -= (d->step > 0 ? d->step : 22) * (e->level + 1);
            }
        }
    }
    w->row++;
}

static void columns_in(struct rd *r, const struct xn *n, struct tab *w, struct rtable *g) {
    for (const struct xn *k = n->kid; k; k = k->next) {
        if (!k->name) continue;
        if (!strcmp(k->name, "table-columns") || !strcmp(k->name, "table-header-columns") ||
            !strcmp(k->name, "table-column-group"))
            columns_in(r, k, w, g);
        if (strcmp(k->name, "table-column")) continue;
        struct chain c = { 0 };
        chain_add(r, &c, "o", xa(k, "style-name"));
        float v = clampf(len_at(&c, "table-column-properties", "column-width", 72), 4, 4000);
        for (int i = CLAMP((int)xnum(k, "number-columns-repeated", 1), 1, 32); i > 0; i--) {
            if (g->ncol >= 32) {
                r->d->lost |= PL_DRAWINGS;
                return;
            }
            w->cols[g->ncol] = k;
            g->w[g->ncol++] = v;
        }
    }
}

static void rows_in(
    struct rd *r, const struct xn *n, struct tab *w, struct obj *o, u32 id, bool head) {  // o NULL: only counted
    for (const struct xn *k = n->kid; k; k = k->next) {
        if (!k->name) continue;
        bool top = !strcmp(k->name, "table-header-rows");
        if (top || !strcmp(k->name, "table-rows") || !strcmp(k->name, "table-row-group"))
            rows_in(r, k, w, o, id, head || top);
        if (strcmp(k->name, "table-row")) continue;
        for (int i = CLAMP((int)xnum(k, "number-rows-repeated", 1), 1, 200); i > 0; i--)
            if (!o) w->rows++;
            else if (w->row < 1000 && r->left > 0) row_in(r, k, w, o, id, head);
    }
}

static void table_in(struct rd *r, const struct xn *t, struct obj *o) {
    struct tab *w = calloc(1, sizeof(*w));
    struct rdoc *d = o->t = box_text("Inter", 18, 0, 0, A_LEFT, 0, 1);
    d->only_table = true;
    d->lcol = r->d->dz->link;
    d->step = 0;
    rp_free(d->p[0]);
    d->np = 0;
    struct rtable *g = rd_table(d, 0);
    u32 id = g->id;
    g->ncol = 0;
    g->pad = 3.6f;
    g->side = 7.2f;
    g->minh = 0;
    g->lines = false;
    w->n = t;
    w->tpl = sty_of(r, 'T', xa(t, "template-name"));
    columns_in(r, t, w, g);
    if (!g->ncol) g->w[g->ncol++] = MAX(o->w, 40);
    rows_in(r, t, w, NULL, id, false);
    rows_in(r, t, w, o, id, false);
    if (!d->np) {
        struct para *p = rp_new(d, 0);
        p->a.tbl = id;
        p->a.span = 1;
        rd_push(d, p);
    }
    g = rd_table(d, id);
    g->top = w->tops > 0;
    for (int i = 0; i < d->np && !w->tops; i++)
        if (d->p[i]->a.va == VC_MIDDLE) d->p[i]->a.va = 0;
    if (d->step <= 0) d->step = 22;
    struct cattr *a = &d->p[0]->r[0].a;  // the usual look
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->n && !d->p[i]->a.head) {
            a = &d->p[i]->r[0].a;
            break;
        }
    d->st[0].c = (struct cattr){ .size = a->size, .font = a->font, .col = a->col };
    colours_tidy(d, a->col);
    rd_ready(d);
    float sum = 0;
    for (int i = 0; i < g->ncol; i++) sum += g->w[i];
    o->kind = OB_TABLE;
    o->ml = o->mr = o->mt = o->mb = 0;
    o->fill = o->fill2 = o->line = 0;
    o->w = d->pw = sum;
    d->stale = true;
    rd_layout(d);
    o->h = d->height;
    free(w);
}

static bool chart_in(struct rd *r, const struct xn *n, struct obj *o) {
    o->bk = bk_new();
    o->ch = odf_chart(o->bk, r->z, n);
    if (!o->ch) {
        bk_free(o->bk);
        o->bk = NULL;
        return false;
    }
    o->kind = OB_CHART;
    if (o->ch->ink == r->ink) o->ch->ink = 0;
    o->fill = o->fill2 = o->line = 0;
    return true;
}

static struct obj *picture_in(
    struct rd *r, const struct xn *n, const struct chain *c, struct obj *o) {  // false: nothing that can be shown
    struct pict *p = NULL;
    for (const struct xn *i = xk(n, "image"); i && !p; i = xnext(i)) p = pic_at(r, xa(i, "href"));
    if (!p) return NULL;
    pict_free(o->pic);
    o->pic = p;
    o->kind = OB_PIC;
    o->op = clampf(part(at(c, GP, "image-opacity"), 1), 0, 1);
    const char *v = at(c, GP, "mirror");
    o->mx = v && strstr(v, "horizontal"), o->my = v && strstr(v, "vertical");
    float t, q, b, l, k = 72 / pic_inch(p);
    if ((v = at(c, GP, "clip")) && !strncmp(v, "rect(", 5)) {
        float e[4] = { 0 };
        int m = 0;
        for (const char *s = v + 5; *s && *s != ')' && m < 4;) {
            while (*s == ' ' || *s == ',') s++;
            e[m++] = odf_len(s, 0);
            while (*s && *s != ' ' && *s != ',' && *s != ')') s++;
        }
        t = e[0], q = e[1], b = e[2], l = e[3];
        float W = MAX(p->w * k, 1), H = MAX(p->h * k, 1);
        o->crop[0] = clampf(l / W, 0, 0.98f), o->crop[1] = clampf(t / H, 0, 0.98f);
        o->crop[2] = clampf(q / W, 0, 0.98f - o->crop[0]), o->crop[3] = clampf(b / H, 0, 0.98f - o->crop[1]);
    }
    o->fill = o->fill2 = 0;
    return o;
}

static int role_of(const char *cls) {
    return IS(cls, "title")      ? RO_TITLE
        : IS(cls, "subtitle")    ? RO_SUB
        : IS(cls, "outline")     ? RO_BODY
        : IS(cls, "graphic")     ? RO_PIC
        : IS(cls, "page-number") ? RO_NUM
        : IS(cls, "footer")      ? RO_FOOT
                                 : RO_NONE;
}

static bool near_(float a, float b) { return fabsf(a - b) < 0.8f; }

static void frame_in(struct rd *r, const struct xn *n) {
    const char *cls = xa(n, "class");
    int role = role_of(cls);
    if (!r->master && role >= RO_NUM) {  // our decks have one setting for all slides
        if (role == RO_NUM) r->d->numbers = true;
        else {
            struct str s = { 0 };
            xtext(xk(n, "text-box"), &s);
            if (s.n && !*r->d->foot) snprintf(r->d->foot, sizeof(r->d->foot), "%s", s.b);
            free(s.b);
        }
        return;
    }
    struct base b;
    base_of(r, n, &b);
    struct chain c = whole(&b);
    struct obj *o = obj_new(OB_BOX);
    names_in(r, n, o);
    spot_in(n, o);
    looks_in(r, &c, o, false);
    const struct xn *k, *box = xk(n, "text-box");
    bool ok = false, empty = IS(xa(n, "placeholder"), "true");
    if ((k = xk(n, "table"))) table_in(r, k, o), ok = true;
    else if (xk(n, "object") && chart_in(r, n, o)) ok = true;
    else if (box) {
        if (o->pic) o->fill = mix(RGB(0xFFFFFF), RGB(0x9AA3B2), 0.5f), pict_free(o->pic), o->pic = NULL;
        area_in(&c, o, false);
        const struct layout *l = r->l;
        const struct obj *q = NULL;
        if (role && !r->master) {
            int idx = role == RO_TITLE ? 0 : role == RO_BODY ? ++r->nbody : 1;
            for (int i = 0; l && i < l->n; i++)
                if (l->o[i]->role == role && l->o[i]->idx == idx) q = l->o[i];
            if (q) {
                o->role = role, o->idx = idx;
                o->own = !(near_(o->x, q->x) && near_(o->y, q->y) && near_(o->w, q->w) && near_(o->h, q->h)) || o->rot;
                *o->name = 0;
            }
        }
        float e = odf_len(xa(box, "corner-radius"), 0);
        if (e > 0) o->shape = SH_ROUND, o->adj[0] = clampf(e / MAX(MIN(o->w, o->h), 0.01f), 0, 0.5f);
        o->t = words_in(r, empty ? NULL : box, &b, q ? r->ink : 0, under(r, o), role == RO_BODY || role == RO_SUB);
        ok = q || o->fill || o->line || any_text(o->t);
        if (ok) upright(&c, o), grown(&c, o, NULL);
    } else if (picture_in(r, n, &c, o)) {
        ok = true;
        if (o->line && !at(&c, GP, "stroke")) o->line = 0;
    } else if (role == RO_PIC && !r->master && empty) {  // a place for a picture that is still empty
        for (int i = 0; r->l && i < r->l->n; i++)
            if (r->l->o[i]->role == RO_PIC) o->role = RO_PIC, o->idx = r->l->o[i]->idx, ok = true;
        if (ok) o->t = words_in(r, NULL, &b, r->ink, r->paper, false);
    }
    if (xk(n, "plugin")) r->d->lost |= PL_VIDEO;
    if (!ok) {
        if (!empty && !box) r->d->lost |= xk(n, "object") ? PL_CHARTS : PL_DRAWINGS;
        obj_free(o);
        return;
    }
    obj_put(r, o);
}

static void things_in(struct rd *r, const struct xn *n) {
    if (++r->depth > 40) {
        r->depth--;
        return;
    }
    for (const struct xn *k = n->kid; k && r->left > 0 && r->s->n < 4000; k = k->next) {
        const char *t = k->name;
        if (!t || IS(xa(k, "display"), "none")) continue;
        if (!strcmp(t, "g")) {
            int was, from = r->s->n;
            group_begin(r, &was);
            things_in(r, k);
            group_end(r, was, from);
        } else if (!strcmp(t, "a")) {
            const char *was = r->href;
            r->href = xa(k, "href");
            things_in(r, k);
            r->href = was;
        } else if (r->master && xa(k, "class") && strcmp(xa(k, "class"), "graphic")) continue;  // places
        else if (!strcmp(t, "frame")) frame_in(r, k);
        else if (!strcmp(t, "custom-shape") || !strcmp(t, "rect") || !strcmp(t, "ellipse") || !strcmp(t, "circle") ||
            !strcmp(t, "caption"))
            shape_in(r, k, t);
        else if (!strcmp(t, "line") || !strcmp(t, "connector") || !strcmp(t, "measure")) wire_in(r, k, t);
        else if (!strcmp(t, "polygon") || !strcmp(t, "polyline") || !strcmp(t, "path") || !strcmp(t, "regular-polygon"))
            path_shape_in(r, k, t);
        else if (!strcmp(t, "scene") || !strcmp(t, "control")) r->d->lost |= PL_DRAWINGS;
        else if (!strcmp(t, "annotation")) r->d->lost |= PL_COMMENTS;
        else if (!strcmp(t, "par") || !strcmp(t, "seq")) {  // of the animations; one that contains nothing is usual
            const struct xn *q = xk(k, "seq");
            if ((q && q->kid) || xk(k, "transitionFilter")) r->d->lost |= PL_ANIM;
        }
    }
    r->depth--;
}

// ---- master pages -------------------------------------------------------------------------------------
static struct bground bg_in(struct rd *r, const struct chain *c, const char *props, bool *set) {
    struct fl f = fill_in(r, c, props, r->d->w, r->d->h, 0, false);
    *set = f.set && (f.a || f.pic);
    if (!*set) return (struct bground){ RGB(0xFFFFFF) };
    return (struct bground){ f.a ? f.a | 0xFF000000 : RGB(0xFFFFFF), f.b ? f.b | 0xFF000000 : 0, f.dir, f.pic };
}

static color middle(const struct bground *b) { return b->pic ? RGB(0x808080) : b->b ? mix(b->a, b->b, 0.5f) : b->a; }

static const struct xn *theme_of(const struct xn *m, const char *name) {
    const struct xn *c = xk(m, "theme/theme-colors/color");
    while (c && !IS(xa(c, "name"), name)) c = xnext(c);
    return c;
}

static void place_add(struct rd *r, struct layout *l, const struct xn *m, const struct xn *f, int role, int idx,
    struct rect where, color ink) {
    static const char *const N[] = { "", "title", "subtitle", "outline1", "outline1", "backgroundobjects",
        "backgroundobjects" };
    struct base b = { 0 };
    if (f) base_of(r, f, &b);
    else {
        const char *n = sfmt("%s-%s", xa(m, "name"), N[role]);
        chain_add(r, &b.up, "r", n);
        if (role == RO_BODY) snprintf(b.outline, sizeof(b.outline), "%s-outline", xa(m, "name"));
    }
    struct chain c = whole(&b);
    struct obj *o = obj_new(OB_BOX);
    if (f) spot_in(f, o), names_in(r, f, o);
    if (where.w > 0) o->x = where.x, o->y = where.y, o->w = where.w, o->h = where.h;
    looks_in(r, &c, o, false);
    if (o->pic) pict_free(o->pic), o->pic = NULL;
    area_in(&c, o, false);
    if (o->fit == FIT_NONE && role < RO_PIC) o->fit = FIT_SHRINK;
    o->role = role;
    o->idx = idx;
    o->t = words_in(r, NULL, &b, ink, under(r, o), role == RO_BODY || role == RO_SUB);
    l->o = realloc(l->o, (l->n + 1) * sizeof(*l->o));
    l->o[l->n++] = o;
}

static const struct xn *class_in(
    const struct xn *n, const char *cls, int which) {  // a frame of a page or a master page
    for (const struct xn *k = n ? n->kid : NULL; k; k = k->next)
        if (k->name && IS(xa(k, "class"), cls) && !which--) return k;
    return NULL;
}

// What places a page has, as PowerPoint calls it; the file only knows which master page it uses.
static const char *type_of(const struct xn *page) {
    bool t = class_in(page, "title", 0), s = class_in(page, "subtitle", 0);
    int o = 0;
    while (o < 3 && class_in(page, "outline", o)) o++;
    if (t && s) return "title";
    if (o > 1) return "twoObj";
    if (o) return "obj";
    if (s) return "cust";
    if (t) {  // a chart or a table in the place of the text
        static const char *const C[] = { "chart", "table", "object", "graphic" };
        for (int i = 0; i < 4; i++)
            if (class_in(page, C[i], 0)) return "obj";
        return "titleOnly";
    }
    return "blank";
}

static const char *type_name(const char *t) {
    static const char *const N[][2] = { { "title", "Title" }, { "obj", "Title and text" }, { "twoObj", "Two columns" },
        { "titleOnly", "Title only" }, { "cust", "Statement" }, { "blank", "Blank" } };
    for (int i = 0; i < LEN(N); i++)
        if (!strcmp(N[i][0], t)) return N[i][1];
    return "Layout";
}

static int layout_of(struct rd *r, const struct xn *m, const char *type, bool plain) {
    const char *name = xa(m, "name"), *show = xa(m, "display-name");
    char own[16] = "";
    int nth;
    bool ours = name && sscanf(name, "Vectra_%15[a-zA-Z0-9]_%d", own, &nth) == 2;
    if (ours) type = own;
    for (int i = 0; i < r->nlay; i++)
        if (r->lay[i].m == m && r->lay[i].plain == plain && !strcmp(r->lay[i].type, type)) return i;
    if (r->nlay >= 240) return 0;
    struct design *z = r->d->dz;
    z->l = realloc(z->l, (z->nl + 1) * sizeof(*z->l));
    struct layout *l = &z->l[z->nl], out = { 0 };
    snprintf(out.type, sizeof(out.type), "%s", type);
    bool other = false;  // the same master page with other places
    for (int i = 0; i < r->nlay; i++) other |= r->lay[i].m == m;
    if (ours || !other)
        snprintf(out.name, sizeof(out.name), "%s%s",
            show && *show ? show
                : name    ? name
                          : "Layout",
            plain ? " (plain)" : "");
    else
        snprintf(out.name, sizeof(out.name), "%.24s: %s%s",
            show && *show ? show
                : name    ? name
                          : "",
            type_name(type), plain ? " (plain)" : "");
    bool was = r->master, set = false;
    struct slide tmp = { 0 }, *s = r->s;
    const struct layout *wl = r->l;
    color wink = r->ink, wpaper = r->paper;
    r->master = true;
    struct chain c = { 0 };
    chain_add(r, &c, "d", xa(m, "style-name"));
    out.bg = bg_in(r, &c, "drawing-page-properties", &set);
    if (!set) {
        struct chain e = { 0 };
        chain_add(r, &e, "r", sfmt("%s-background", name ? name : ""));
        out.bg = bg_in(r, &e, GP, &set);
    }
    r->paper = middle(&out.bg);
    // the colour of texts: the one of the theme that can be read, or what the styles say
    struct chain q = { 0 };
    chain_add(r, &q, "r", sfmt("%s-outline1", name ? name : ""));
    color dark = hex(xa(theme_of(m, "dark1"), "color")), light = hex(xa(theme_of(m, "light1"), "color")),
          text = look_in(r, &q, 18).col, ink;
    float paper = out.bg.pic ? 0.5f : luma(r->paper);
    ink = dark && light ? fabsf(luma(dark) - paper) >= fabsf(luma(light) - paper) ? dark : light
        : text          ? text
                        : readable(r->paper);
    struct chain e = { 0 };
    const struct xn *ft = class_in(m, "title", 0);
    if (ft) {
        struct base b;
        base_of(r, ft, &b);
        e = para_chain(r, &b, NULL, 0);
    } else chain_add(r, &e, "r", sfmt("%s-title", name ? name : ""));
    color head = look_in(r, &e, 18).col;
    if (!out.bg.pic && head && fabsf(luma(ink) - paper) < 0.35f && fabsf(luma(head) - paper) > fabsf(luma(ink) - paper))
        ink = head;
    if (out.bg.pic && head) ink = head;
    out.ink = r->ink = ink;
    r->s = &tmp;
    r->l = NULL;
    if (!plain) things_in(r, m);
    out.o = tmp.o, out.n = tmp.n;
    float W = r->d->w, H = r->d->h;
    struct obj at_ = { 0 };
    const struct xn *fo = class_in(m, "outline", 0), *fs = class_in(m, "subtitle", 0);
    if (fo) spot_in(fo, &at_);
    struct rect body = fo && at_.w > 1 ? R(at_.x, at_.y, at_.w, at_.h) : R(W * 0.07f, H * 0.26f, W * 0.86f, H * 0.62f),
                none = { 0 };
    bool two = !strcmp(type, "twoObj");
#define TYPE(t) !strcmp(type, t)
    if (ours)
        for (const struct xn *k = m->kid; k; k = k->next) {
            int role = k->name ? role_of(xa(k, "class")) : 0, idx = role == RO_TITLE ? 0 : 1;
            if (!role || strcmp(k->name, "frame")) continue;
            for (int i = 0; i < out.n && role != RO_TITLE; i++)
                idx = out.o[i]->role && out.o[i]->idx >= idx ? out.o[i]->idx + 1 : idx;
            place_add(r, &out, m, k, role, role == RO_BODY && !two ? 1 : idx, none, ink);
        }
    else {
        if (!TYPE("blank") && !TYPE("cust"))
            place_add(r, &out, m, ft, RO_TITLE, 0, ft ? none : R(W * 0.07f, H * 0.06f, W * 0.86f, H * 0.16f), ink);
        if (TYPE("title") || TYPE("cust")) place_add(r, &out, m, fs, RO_SUB, 1, fs ? none : body, ink);
        if (TYPE("obj")) place_add(r, &out, m, fo, RO_BODY, 1, body, ink);
        if (two)
            for (int i = 0; i < 2; i++)
                place_add(r, &out, m, fo, RO_BODY, i + 1,
                    R(body.x + i * body.w * 0.515f, body.y, body.w * 0.485f, body.h), ink);
        const struct xn *k = class_in(m, "page-number", 0);
        if (k) place_add(r, &out, m, k, RO_NUM, 1, none, ink);
        if ((k = class_in(m, "footer", 0))) place_add(r, &out, m, k, RO_FOOT, 1, none, ink);
    }
#undef TYPE
    r->master = was;
    r->s = s;
    r->l = wl;
    r->ink = wink, r->paper = wpaper;
    *l = out;
    z->nl++;
    r->lay = realloc(r->lay, (r->nlay + 1) * sizeof(*r->lay));
    r->lay[r->nlay] = (struct lay){ .m = m, .plain = plain };
    snprintf(r->lay[r->nlay].type, sizeof(r->lay[0].type), "%s", type);
    return r->nlay++;
}

static void design_in(struct rd *r, const struct xn *m) {  // colours and fonts of the first master page
    struct design *z = r->d->dz, *own = design_new(0, r->d->w, r->d->h);
    static const char *const A[] = { "accent1", "accent2", "accent3", "accent4", "accent5", "accent6" };
    for (int i = 0; i < 6; i++) {
        color c = hex(xa(theme_of(m, A[i]), "color"));
        z->ac[i] = c ? c : own->ac[i];
    }
    color c = hex(xa(theme_of(m, "hyperlink"), "color"));
    z->link = c ? c : RGB(0x0563C1);
    design_free(own);
    r->master = true;
    struct chain q = { 0 }, t = { 0 }, o = { 0 };
    bool set;
    chain_add(r, &q, "d", xa(m, "style-name"));
    struct bground b = bg_in(r, &q, "drawing-page-properties", &set);
    chain_add(r, &t, "r", sfmt("%s-title", xa(m, "name") ? xa(m, "name") : ""));
    chain_add(r, &o, "r", sfmt("%s-outline1", xa(m, "name") ? xa(m, "name") : ""));
    struct look h = look_in(r, &t, 32), l = look_in(r, &o, 20);
    r->master = false;
    color dark = hex(xa(theme_of(m, "dark1"), "color")), light = hex(xa(theme_of(m, "light1"), "color")),
          d2 = hex(xa(theme_of(m, "dark2"), "color")), l2 = hex(xa(theme_of(m, "light2"), "color"));
    z->bg = b.pic ? RGB(0xFFFFFF) : b.a;
    if (dark && light) {
        bool turn = fabsf(luma(dark) - luma(z->bg)) < fabsf(luma(light) - luma(z->bg));
        z->ink = turn ? light : dark;
        z->bg2 = turn ? d2 : l2, z->ink2 = turn ? l2 : d2;
    } else z->ink = l.col ? l.col : readable(z->bg);
    if (!z->bg2) z->bg2 = mix(z->bg, z->ink, 0.08f);
    if (!z->ink2) z->ink2 = mix(z->ink, z->bg, 0.3f);
    pict_free(b.pic);
    strcpy(z->head, h.font);
    strcpy(z->body, l.font);
    const char *n = xa(xk(m, "theme"), "name");
    if (!n || !*n) n = xa(m, "display-name");
    if (!n || !*n) n = xa(m, "name");
    snprintf(z->name, sizeof(z->name), "%s", n && *n ? n : "Design");
    z->dark = luma(z->bg) < 0.4f;
}

// ---- pages --------------------------------------------------------------------------------------------
static float seconds(const char *v) {  // "PT00H00M05S", "5s"
    float t = 0;
    for (const char *s = v; s && *s;) {
        char *e;
        float n = strtof(s, &e);
        if (e == s) {
            s++;
            continue;
        }
        t += *e == 'H' ? n * 3600 : *e == 'M' ? n * 60 : n;
        s = e;
    }
    return isfinite(t) ? clampf(t, 0, 86400) : 0;
}

static void show_in(struct slide *s, const struct chain *c) {  // how it comes and goes
    const char *D = "drawing-page-properties", *t = at(c, D, "type"), *old = at(c, D, "transition-style"),
               *v = at(c, D, "transition-speed");
    s->tsec = IS(v, "slow") ? 0.9f : IS(v, "fast") ? 0.3f : 0.5f;
    if (t && *t)
        s->trans = !strcmp(t, "pushWipe") || !strcmp(t, "slideWipe") ? TR_PUSH
            : !strcmp(t, "zoom")                                     ? TR_ZOOM
            : !strcmp(t, "fade") || !strcmp(t, "dissolve")           ? TR_FADE
            : strcasestr(t, "wipe")                                  ? TR_WIPE
                                                                     : TR_FADE;
    else if (old && strcmp(old, "none"))
        s->trans = strstr(old, "move") || strstr(old, "uncover") ? TR_PUSH
            : strstr(old, "dissolve")                            ? TR_FADE
                                                                 : TR_WIPE;
    if (IS(at(c, D, "transition-type"), "automatic")) s->stay = seconds(at(c, D, "duration"));
    s->hidden = IS(at(c, D, "visibility"), "hidden");
}

static char *decl(const struct rd *r, const char *kind, const char *name) {  // the text of a footer; a new one
    for (const struct xn *k = name ? xk(r->body, kind) : NULL; k; k = xnext(k)) {
        if (!IS(xa(k, "name"), name)) continue;
        struct str s = { 0 };
        xtext(k, &s);
        return s.b;
    }
    return NULL;
}

static void page_in(struct rd *r, const struct xn *n, const struct xn *m, int k) {
    struct deck *d = r->d;
    struct slide *s = calloc(1, sizeof(*s));
    s->ref = 1;
    s->uid = r->uid0 + k;
    struct chain c = { 0 };
    const char *D = "drawing-page-properties";
    chain_add(r, &c, "d", xa(n, "style-name"));
    show_in(s, &c);
    s->lay = layout_of(r, m, type_of(n), IS(at(&c, D, "background-objects-visible"), "false"));
    slide_put(d, d->ns, s);
    if (IS(at(&c, D, "background-visible"), "false")) s->bg = (struct bground){ RGB(0xFFFFFF) }, s->own_bg = true;
    else {
        s->bg = bg_in(r, &c, D, &s->own_bg);
        if (!s->own_bg) s->bg = (struct bground){ 0 };
    }
    r->s = s;
    r->at = k;
    r->l = &d->dz->l[s->lay];
    r->nbody = r->depth = r->group = 0;
    r->ink = ink_of(d, s);
    struct bground b = bg_of(d, s);
    r->paper = middle(&b);
    if (IS(at(&c, D, "display-page-number"), "true")) d->numbers = true;
    if (IS(at(&c, D, "display-footer"), "true") && !*d->foot) {
        char *f = decl(r, "footer-decl", xa(n, "use-footer-name"));
        if (f) snprintf(d->foot, sizeof(d->foot), "%s", f);
        free(f);
    }
    things_in(r, n);
    const struct xn *f = class_in(xk(n, "notes"), "notes", 0);
    if (f && (xk(f, "text-box/p") || xk(f, "text-box/list"))) {
        struct base e;
        base_of(r, f, &e);
        color paper = r->paper;
        r->paper = RGB(0xFFFFFF);
        struct rdoc *t = words_in(r, xk(f, "text-box"), &e, 0, RGB(0xFFFFFF), false);
        r->paper = paper;
        if (any_text(t)) {
            t->ink = 0;
            for (int i = 0; i < t->np; i++) {  // in the size of our notes
                t->p[i]->a.after = 4;
                t->p[i]->a.line = 1.2f;
                for (int q = 0; q < t->p[i]->nr; q++) t->p[i]->r[q].a.size = 26, t->p[i]->r[q].a.font = 0;
            }
            t->st[0] = notes_new()->st[0];
            snprintf(t->font[0], sizeof(t->font[0]), "Inter");
            t->ft[0] = fnt_of("Inter");
            s->notes = t;
        } else rd_free(t);
    }
}

int odp_load(struct deck *d, struct zipf *z, char *err, int en) {
    struct xml *con = zip_xml(z, "content.xml"), *sty = zip_xml(z, "styles.xml");
    const struct xn *root = con ? xk(con->root, "document-content") : NULL,
                    *s = sty ? xk(sty->root, "document-styles") : NULL, *body = xk(root, "body/presentation");
    if (!body) body = xk(root, "body/drawing");
    if (!body) {
        char *l = zip_get(z, "META-INF/manifest.xml", NULL);
        bool locked = l && strstr(l, "encryption-data");
        free(l);
        snprintf(err, en,
            root         ? "There is no presentation in this file."
                : locked ? "The file has a password, such files cannot be read."
                         : "The file is damaged.");
        xml_free(con);
        xml_free(sty);
        return -1;
    }
    struct rd *r = calloc(1, sizeof(*r));
    r->z = z;
    r->d = d;
    r->body = body;
    r->left = 8 << 20;
    r->paper = RGB(0xFFFFFF);
    styles_in(r, xk(s, "font-face-decls"), 2);
    styles_in(r, xk(root, "font-face-decls"), 2);
    styles_in(r, xk(s, "styles"), 2);
    styles_in(r, xk(s, "automatic-styles"), 1);
    styles_in(r, xk(root, "automatic-styles"), 0);
    while (d->ns) slide_drop(d, d->ns - 1);
    design_free(d->dz);
    struct design *dz = d->dz = calloc(1, sizeof(*dz));
    dz->ref = 1;
    for (const struct xn *p = xk(body, "page"); p && r->npage < 3000; p = xnext(p)) {
        if (!(r->npage & 63)) r->page = realloc(r->page, (r->npage + 64) * sizeof(*r->page));
        u32 u = new_uid();
        if (!r->npage) r->uid0 = u;
        r->page[r->npage++] = xa(p, "name");
    }
    const struct xn *first = xk(s, "master-styles/master-page"), *m = first;
    const char *want = xa(xk(body, "page"), "master-page-name");
    while (m && !IS(xa(m, "name"), want)) m = xnext(m);
    if (!m) m = first;
    r->master = true;
    const struct xn *pl = xk(sty_of(r, 'L', xa(m, "page-layout-name")), "page-layout-properties");
    r->master = false;
    d->w = clampf(odf_len(xa(pl, "page-width"), 793.7), 72, 4032);
    d->h = clampf(odf_len(xa(pl, "page-height"), 595.3), 72, 4032);
    struct xn none = { 0 };
    if (!m) m = &none;
    design_in(r, m);
    if (xa(m, "name") && !strncmp(xa(m, "name"), "Vectra_", 7))
        for (const struct xn *q = first; q; q = xnext(q))
            layout_of(r, q, "cust", false);  // a file of ours: all of them
    int k = 0;
    for (const struct xn *p = xk(body, "page"); p && k < r->npage; p = xnext(p), k++) {
        const struct xn *q = first;
        while (q && !IS(xa(q, "name"), xa(p, "master-page-name"))) q = xnext(q);
        page_in(r, p, q ? q : m, k);
    }
    if (!d->ns || strncmp(xa(m, "name") ? xa(m, "name") : "", "Vectra_", 7)) {  // what new slides may need
        static const char *const T[] = { "title", "obj", "twoObj", "titleOnly", "blank" };
        for (int i = 0; i < LEN(T); i++) {
            bool have = false;
            for (int q = 0; q < dz->nl; q++) have |= !strcmp(dz->l[q].type, T[i]);
            if (!have) layout_of(r, m, T[i], false);
        }
    }
    if (!d->ns) slide_put(d, 0, slide_new(d, 0));
    struct xml *me = zip_xml(z, "meta.xml");
    if (me) {
        const struct xn *q = xk(me->root, "document-meta/meta");
        struct str t = { 0 };
        xtext(xk(q, "title"), &t);
        snprintf(d->title, sizeof(d->title), "%s", t.n ? t.b : "");
        t.n = 0;
        xtext(xk(q, "initial-creator") ? xk(q, "initial-creator") : xk(q, "creator"), &t);
        snprintf(d->author, sizeof(d->author), "%s", t.n ? t.b : "");
        free(t.b);
        xml_free(me);
    }
    for (int i = 0; i < r->npic; i++) pict_free(r->pic[i].p);
    free(r->pic);
    free(r->st);
    free(r->page);
    free(r->lay);
    free(r);
    xml_free(con);
    xml_free(sty);
    deck_ready(d);
    return 0;
}
