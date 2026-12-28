// SPDX-License-Identifier: GPL-3.0-or-later
// PDF files become texts, tables and slides: takes what pdflay.c finds on the pages and builds the documents.
#include "convert.h"
#include "pdfdoc.h"
#include "pixout.h"

struct names {
    struct str *o;
};
static void made_one(void *arg, const char *path) { putf(((struct names *)arg)->o, "%s\n", path); }

int pdf_pages(const char *path, const struct cvopt *o, const char *out, int kind, struct str *made, char *err, int n) {
    struct pbfile *f = pb_open(path, o->pw, o->from, o->to, true, err, n);
    if (!f) return -1;
    struct names g = { made };
    int r = pb_pictures(f, out, po_kind(sfmt("x.%s", CKIND[kind].ext)), o->dpi, o->quality, made_one, &g, err, n);
    pb_close(f);
    return r;
}

int pdf_join(char *const *in, int k, const char *out, const struct cvopt *o, char *err, int n) {
    return pb_join(in, k, out, o->pw, o->from, o->to, err, n);
}

// ---- texts
// --------------------------------------------------------------------------------------------------------------
struct facts {  // about a paragraph of the running text, for finding the headings
    int p, page, letters, lines;
    float size, gap;
    bool bold, mono, top;
    u32 rgb;
};
struct make {
    struct rdoc *d;
    const struct pbbook *b;
    const struct pbpage *g;
    bool pictures;
    int page;  // counted from the first one that is wanted
    struct facts *f;
    int nf, cf;
    // the paragraph that may go on in the next column or on the next page
    int open, since, flow;
    float open_size;
    bool open_bold, open_full;
    // the block above: its lower edge, size, column
    const struct pblock *above;
    float low, size;
    bool fresh;  // the next paragraph starts a page
    // lists: places of the marks of each level, last numbers, the list
    int deep, was[9], lst, nlst;
    float at[9];
    // first lines go in so far
    float first;
    int firsts;
    // the table that ends the page before
    u32 table;
    float *tx;
    int tcols, trows;
    char *thead;
    int pic;  // the paragraph with pictures next to each other, or -1
    float py0, py1, px0, px1;
    int scans;
    color back;  // slides: what cells without a colour stand on
};

static const char *face(const char *name, int kind) {
    return *name ? name : kind == 1 ? "Times New Roman" : kind == 2 ? "Courier New" : "Arial";
}

static bool dark(u32 c) {
    int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255, hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b));
    return hi < 0x38 && hi - lo < 0x18;
}
static bool light(u32 c) { return (c >> 16 & 255) > 236 && (c >> 8 & 255) > 236 && (c & 255) > 236; }
static color shade_of(u32 c) {
    return !c || ((c >> 16 & 255) > 250 && (c >> 8 & 255) > 250 && (c & 255) > 250) ? 0 : RGB(c & 0xFFFFFF);
}

// the letters of q from byte `from` on
static void words_in(struct make *m, struct para *p, const struct pbpara *q, int from, bool on_dark) {
    struct rdoc *d = m->d;
    for (int i = 0, at = 0; i < q->nr; at += q->r[i++].n) {
        const struct pbrun *r = &q->r[i];
        int a = MAX(at, from), n = at + r->n - a;
        if (n <= 0) continue;
        const struct pbfont *k = r->font < m->g->nfont ? &m->g->font[r->font] : NULL;
        struct cattr c = { .size =
                               CLAMP((int)((fabsf(r->size - q->size) < .8f ? q->size : r->size) * 2 + .5f), 2, 1600),
            .fl = r->fl & 63 };
        c.font = rd_font(d, face(k ? k->name : "", k ? k->kind : 0));
        c.col = m->back                                   ? r->rgb & 0xFFFFFF ? RGB(r->rgb & 0xFFFFFF) : 0
            : dark(r->rgb) || (light(r->rgb) && !on_dark) ? 0
                                                          : RGB(r->rgb);
        c.hi = r->hi ? RGB(r->hi) : 0;
        if (r->link && r->link <= m->g->nlink && *m->g->link[r->link - 1] != '#')
            c.link = rd_link(d, m->g->link[r->link - 1]);
        rp_add(p, q->s + a, n, c);
    }
}

static void look_at(const struct make *m, const struct pbpara *q, bool *bold, bool *mono, u32 *rgb) {  // of all letters
    *bold = *mono = q->nr > 0;
    int most = 0;
    for (int i = 0, at = 0; i < q->nr; at += q->r[i++].n) {
        bool any = false;
        for (int k = at; k < at + q->r[i].n && !any; k++) any = (u8)q->s[k] > ' ';
        if (!any) continue;
        if (!(q->r[i].fl & PB_BOLD)) *bold = false;
        if (q->r[i].font >= m->g->nfont || m->g->font[q->r[i].font].kind != 2) *mono = false;
        if (q->r[i].n > most) most = q->r[i].n, *rgb = q->r[i].rgb;
    }
}

static int letters_of(const char *s, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) k += (u8)s[i] > ' ' && ((u8)s[i] & 0xC0) != 0x80;
    return k;
}

static void list_in(struct make *m, struct para *p, const struct pbpara *q) {
    float x = q->left + q->first;
    if (m->lst < 0) m->deep = 0, m->at[0] = x, m->lst = 0, memset(m->was, 0, sizeof(m->was));
    else if (x > m->at[m->deep] + 6 && m->deep < 8) m->at[++m->deep] = x, m->was[m->deep] = 0;
    else
        while (m->deep > 0 && x < m->at[m->deep] - 4) m->deep--;
    p->a.level = m->deep;
    int l = m->deep, v = list_parse(q->mark, m->was[l], &p->a);
    p->a.level = l;
    if (v) {
        if (!m->lst || (!l && v != m->was[0] + 1)) m->lst = ++m->nlst, memset(m->was, 0, sizeof(m->was));
        if (v != m->was[l] + 1) p->a.start = v;
        p->a.lst = m->lst;
    }
    m->was[l] = v;
    for (int k = l + 1; k < 9; k++) m->was[k] = 0;
}

static float line_of(const struct make *m, const struct pbpara *q, int font) {  // the factor that programs want
    if (m->back)
        return q->lines > 1 && q->lead > 0 ? clampf(roundf(q->lead / MAX(q->size, 1) / 1.2f * 100) / 100, .5f, 4) : 1;
    float step = q->lead > 0 && q->lines > 1 ? q->lead / q->size : m->b->lead;
    if (step < .8f || step > 3.2f) return 1.1f;
    return clampf(roundf(step / pb_natural(m->d->font[font], rd_family(m->d->font[font])) * 50) / 50, .7f, 3);
}

static float gap_over(const struct make *m, const struct pblock *k) {  // free room above a paragraph
    const struct pbpara *q = k->p;
    float g = q->gap;
    if (!m->above) return MAX(0, k->y0 - m->b->top);
    if (m->above->flow != k->flow || m->above->kind != PB_PARA) {
        bool below = k->y0 > m->above->y1 - 1;
        g = below ? k->y0 - m->above->y1 - .12f * q->size : 0;
    }
    return MAX(0, g);
}

static bool ended(const char *s, int n) {  // a sentence is over
    while (n > 0 &&
        (s[n - 1] == ' ' || s[n - 1] == '"' || s[n - 1] == ')' ||
            (n > 2 && ((u8)s[n - 1] & 0xC0) == 0x80 && (!strncmp(s + n - 3, "”", 3) || !strncmp(s + n - 3, "’", 3)) &&
                (n -= 2))))
        n--;
    return n > 0 && (strchr(".!?:;", s[n - 1]) != NULL);
}

static bool go_on(struct make *m, const struct pblock *k,
    bool bold) {  // the rest of a paragraph that a column or page has cut in two
    const struct pbpara *q = k->p;
    if (m->open < 0 || m->since > 8 || *q->mark || !q->n || q->align == PB_CENTER || q->align == PB_RIGHT) return false;
    if (m->above && m->above->flow == k->flow && m->above->kind == PB_PARA) return false;
    struct para *p = m->d->p[m->open];
    if (fabsf(m->open_size - q->size) > .3f || m->open_bold != bold || !p->n) return false;
    bool cut = p->s[p->n - 1] == '-' && p->n > 1 && isalpha((u8)p->s[p->n - 2]) && islower((u8)*q->s);
    if (!cut && (!q->goes || !m->open_full || ended(p->s, p->n))) return false;
    if (cut) rp_cut(p, p->n - 1, p->n);
    else rp_add(p, " ", 1, p->r[p->nr - 1].a);
    words_in(m, p, q, 0, false);
    if (q->align == PB_JUSTIFY && p->a.align == A_LEFT) p->a.align = A_JUSTIFY;
    struct facts *f = m->nf && m->f[m->nf - 1].p == m->open ? &m->f[m->nf - 1] : NULL;
    if (f) f->letters += letters_of(q->s, q->n), f->lines += q->lines;
    m->open_full = q->full, m->since = 0;
    return true;
}

// A font that only this file has is replaced by another one. On a slide its letters must not need more room.
static void fit_letters(struct make *m, struct pbpara *q) {
    float ours = 0;
    for (int i = 0, at = 0; i < q->nr; at += q->r[i++].n) {
        const struct pbrun *r = &q->r[i];
        const struct pbfont *f = r->font < m->g->nfont ? &m->g->font[r->font] : NULL;
        if (f && *f->name) return;
        if (r->fl & (PB_SUPER | PB_SUB)) continue;
        struct cattr c = { .size = r->size * 2 + .5f,
            .fl = r->fl & (C_BOLD | C_ITALIC),
            .font = rd_font(m->d, face("", f ? f->kind : 0)) };
        int t = rd_face(m->d, &c);
        for (int a = at, b; a < at + r->n; a = b) {
            for (b = a; b < at + r->n && (u8)q->s[b] > ' '; b++) {}
            if (b > a) ours += text_wn(t, r->size, q->s + a, b - a);
            else b++;
        }
    }
    float z = ours > 1 && q->wide > 1 ? q->wide / ours : 1;
    q->wide = 0;
    if (z > .985f || z < .5f) return;
    z = MAX(z, .7f), q->size = MAX(floorf(q->size * z * 2 + .2f) / 2, 1);
    for (int i = 0; i < q->nr; i++) q->r[i].size = MAX(floorf(q->r[i].size * z * 2 + .2f) / 2, 1);
}

static struct para *para_in(struct make *m, const struct pblock *k, struct pattr *cell, color ground) {
    const struct pbpara *q = k->p;
    struct rdoc *d = m->d;
    if (m->back) fit_letters(m, k->p);
    bool bold, mono;
    u32 rgb = 0;
    look_at(m, q, &bold, &mono, &rgb);
    if (!cell && go_on(m, k, bold)) return NULL;
    struct para *p = rp_new(d, S_NORMAL);
    p->a = cell ? *cell : (struct pattr){ 0 };
    p->a.align = q->rtl && q->align == PB_LEFT ? A_RIGHT : q->align;
    if (q->nr) {
        const struct pbfont *f = q->r[0].font < m->g->nfont ? &m->g->font[q->r[0].font] : NULL;
        p->a.line = line_of(m, q, rd_font(d, face(f ? f->name : "", f ? f->kind : 0)));
    }
    if (!cell) p->a.shade = shade_of(q->shade);
    color under = p->a.shade ? p->a.shade : ground;
    bool part = false;  // 2.3.1: other programs would count without the numbers in front of it
    for (const char *s = q->mark; *s && !part; s++) part = *s == '.' && isdigit((u8)s[1]);
    if (part) {
        const struct pbfont *k0 = q->nr && q->r[0].font < m->g->nfont ? &m->g->font[q->r[0].font] : NULL;
        struct cattr c = { .size = CLAMP((int)(q->size * 2 + .5f), 2, 1600),
            .fl = q->nr ? q->r[0].fl & C_BOLD : 0,
            .font = rd_font(d, face(k0 ? k0->name : "", k0 ? k0->kind : 0)) };
        rp_add(p, q->mark, -1, c), rp_add(p, "\t", 1, c);
        float at = q->text - q->x0 + MAX(0, q->left + q->first);
        if (at > 4) tab_put(p->a.tab, at, TS_LEFT, TL_NONE);
    }
    const struct rtable *grid = cell ? rd_table(d, cell->tbl) : NULL;
    for (int i = 0; i < q->ntab; i++) {
        float at = MAX(q->tab[i].at - (grid ? grid->side : 0), 1), room = floorf((d->pw - d->ml - d->mr) * 2) / 2;
        if (q->tab[i].how == 2 && !cell && at > room && at < room + 6)
            at = room;  // a hair behind the edge: other programs would wrap
        tab_put(p->a.tab, at,
            q->tab[i].how == 2       ? TS_RIGHT
                : q->tab[i].how == 1 ? TS_CENTER
                                     : TS_LEFT,
            q->tab[i].dots ? TL_DOTS : TL_NONE);
    }
    words_in(m, p, q, 0, under && !light(under));
    if (*q->mark && !part) {
        list_in(m, p, q);
    } else if (!cell || q->left > 0) {
        p->a.left = clampf(roundf(q->left * 2) / 2, 0, 300);
        p->a.first = clampf(roundf(q->first * 2) / 2, -200, 200);
        p->a.right = clampf(roundf(q->right * 2) / 2, 0, 300);
        if (q->lines > 1 && p->a.first > 3 && !p->a.left) m->first = p->a.first, m->firsts++;
        // a single line that starts where the first lines of others do
        if (q->lines == 1 && m->firsts > 1 && fabsf(p->a.left - m->first) < 1.6f) p->a.first = p->a.left, p->a.left = 0;
    }
    if (cell) {
        if (m->size > 0) p->a.before = MAX(0, roundf(q->gap));
        rd_push(d, p);
        return p;
    }
    float g = gap_over(m, k);
    if (m->fresh) p->a.page_break = m->page > 0, m->fresh = false;
    p->a.before = m->above || g > 40 ? clampf(roundf(g * 2) / 2, 0, 400) : 0;
    if (!*q->mark && (q->left < 8 || q->size > m->b->body * 1.1f)) m->deep = 0;
    rd_push(d, p);
    if (m->nf == m->cf && !(m->f = realloc(m->f, (m->cf = m->cf * 2 + 64) * sizeof(*m->f)))) abort();
    m->f[m->nf++] =
        (struct facts){ d->np - 1, m->page, letters_of(q->s, q->n), q->lines, q->size, g, bold, mono, !m->above, rgb };
    if (q->size > m->b->body - .8f || q->size >= m->open_size)
        m->open = d->np - 1, m->open_size = q->size, m->open_bold = bold, m->open_full = q->full, m->since = 0;
    return p;
}

static int pic_no(struct make *m, const struct pblock *k, float room) {
    if (!k->pic || !k->pic->data) return 0;
    float w = MAX(k->x1 - k->x0, 1), h = MAX(k->y1 - k->y0, 1), q = MIN(1, room / w);
    float most = (m->d->ph - m->d->mt - m->d->mb) * .94f;
    if (h * q > most) q = most / h;
    return rd_pic(m->d, k->pic->data, k->pic->n, k->pic->ext, w * q, h * q);
}

static void picture_in(struct make *m, const struct pblock *k, struct pattr *cell, float room) {
    struct rdoc *d = m->d;
    int n = pic_no(m, k, room);
    if (!n) return;
    struct cattr a = d->st[0].c;
    float w = k->x1 - k->x0;
    // next to the picture before
    if (!cell && m->pic >= 0 && m->pic == d->np - 1 &&
        MIN(k->y1, m->py1) - MAX(k->y0, m->py0) > .6f * MIN(k->y1 - k->y0, m->py1 - m->py0) && k->x0 > m->px1 - 3 &&
        k->x1 - m->px0 < room + 4) {
        struct para *p = d->p[m->pic];
        rp_add(p, " ", 1, a);
        a.pic = n;
        rp_add(p, "\xEF\xBF\xBC", 3, a);
        m->px1 = k->x1, m->py1 = MAX(m->py1, k->y1);
        if (fabsf((m->px0 + m->px1) / 2 - (m->b->left + m->g->w - m->b->right) / 2) < 14)
            p->a.align = A_CENTER, p->a.left = 0;
        return;
    }
    struct para *p = rp_new(d, S_NORMAL);
    p->a = cell ? *cell : (struct pattr){ 0 };
    p->a.line = 1;
    a.pic = n;
    rp_add(p, "\xEF\xBF\xBC", 3, a);
    float left = k->cx1 > k->cx0 ? k->cx0 : m->b->left, right = k->cx1 > k->cx0 ? k->cx1 : m->g->w - m->b->right,
          mid = (k->x0 + k->x1) / 2;
    if (!cell && w < .9f * (right - left)) {
        if (fabsf(mid - (left + right) / 2) < 14) p->a.align = A_CENTER;
        else if (k->x1 > right - 10 && k->x0 > (left + right) / 2) p->a.align = A_RIGHT;
        else p->a.left = clampf(roundf(k->x0 - left), 0, MAX(0, right - left - w));
    }
    if (!cell) {
        if (m->fresh) p->a.page_break = m->page > 0, m->fresh = false;
        float g = m->above ? k->y0 - m->above->y1 : k->y0 - m->b->top > 40 ? k->y0 - m->b->top : 0;
        p->a.before = clampf(roundf(g), 0, 300);
        m->pic = d->np, m->py0 = k->y0, m->py1 = k->y1, m->px0 = k->x0, m->px1 = k->x1;
    }
    rd_push(d, p);
}

static char *cell_words(const struct pbcell *c) {
    struct str s = { 0 };
    put(&s, "", 0);
    for (int i = 0; i < c->nb; i++)
        if (c->b[i].kind == PB_PARA) put(&s, c->b[i].p->s, c->b[i].p->n), put(&s, "\n", 1);
    return s.b;
}

static char *row_words(const struct pbtable *t, int row) {
    struct str s = { 0 };
    put(&s, "", 0);
    for (int i = 0; i < t->nc; i++)
        if (t->c[i].row == row) {
            char *w = cell_words(&t->c[i]);
            putf(&s, "%d:", t->c[i].col), put(&s, w, -1);
            free(w);
        }
    return s.b;
}

static int by_place(const void *a, const void *b) {
    const struct pbcell *x = *(struct pbcell *const *)a, *y = *(struct pbcell *const *)b;
    return x->row != y->row ? x->row - y->row : x->col - y->col;
}

static int by_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}
static void table_in(struct make *m, const struct pblock *k) {
    struct rdoc *d = m->d;
    const struct pbtable *t = k->t;
    if (t->rows < 1 || t->cols < 1) return;
    char *head = row_words(t, 0);
    float *tall = calloc(t->rows + 1, sizeof(*tall)), *pads = malloc((t->nc + 1) * sizeof(*pads)), pad = 2,
          side = 1e9f;  // tall: the texts of each row
    if (!tall || !pads) abort();
    int np = 0;
    for (int i = 0; i < t->nc; i++) {
        const struct pbcell *c = &t->c[i];
        if (!c->nb || c->row + MAX(c->down, 1) > t->rows || c->col + MAX(c->span, 1) > t->cols) continue;
        bool edge = !t->lines && t->rows > 3 &&
            (!c->row || c->row + MAX(c->down, 1) == t->rows);  // these say less about the room between the rows
        float high = 0, x0 = 1e9f, x1 = -1e9f;
        for (int q = 0; q < c->nb; q++) {
            const struct pbpara *p = c->b[q].kind == PB_PARA ? c->b[q].p : NULL;
            x0 = MIN(x0, c->b[q].x0), x1 = MAX(x1, c->b[q].x1);
            if (!p || p->turn) {
                high += c->b[q].y1 - c->b[q].y0;
                continue;
            }
            const struct pbfont *f = p->nr && p->r[0].font < m->g->nfont ? &m->g->font[p->r[0].font] : NULL;
            int font = rd_font(d, face(f ? f->name : "", f ? f->kind : 0));
            high += p->lines * p->size * (m->back ? 1.2f : pb_natural(d->font[font], rd_family(d->font[font]))) *
                    line_of(m, p, font) +
                (q ? p->gap : 0);
        }
        if (c->down < 2) tall[c->row] = MAX(tall[c->row], high);
        if (!edge) pads[np++] = (t->y[c->row + MAX(c->down, 1)] - t->y[c->row] - high) / 2;
        side = MIN(side, MAX(0, MIN(x0 - t->x[c->col], t->x[c->col + MAX(c->span, 1)] - x1)));
    }
    qsort(pads, np, sizeof(*pads), by_float);
    if (np) pad = pads[np / 4] - .4f;
    free(pads);
    int cols = MIN(t->cols, LEN(((struct rtable *)0)->w)), from = 0, base = 0;
    u32 id = 0;
    // the rest of a table that did not fit on the page before
    if (m->table && !m->above && m->tcols == t->cols) {
        bool same = true;
        for (int i = 0; i <= t->cols && same; i++) same = fabsf(t->x[i] - m->tx[i]) < 4;
        if (same) id = m->table, base = m->trows, from = t->rows > 1 && m->thead && *head && !strcmp(head, m->thead);
        if (same) m->fresh = false;
    }
    if (!id) {
        struct rtable *r = rd_table(d, 0);
        id = r->id;
        r->ncol = cols, r->lines = t->lines, r->top = true;
        r->grid = t->lines && t->rgb && !dark(t->rgb) ? RGB(t->rgb) : t->lines ? RGB(0x808080) : 0;
        for (int i = 0; i < cols; i++) r->w[i] = clampf(t->x[i + 1] - t->x[i], 3, 1500);
        if (k->cx1 > k->cx0) {  // where it stands between the edges of its column
            float a = t->x[0] - k->cx0, b = k->cx1 - t->x[t->cols];
            if (fabsf(a - b) < 5 && a > 8) r->at = A_CENTER;
            else if (fabsf(b) < 5 && a > 40) r->at = A_RIGHT;
            else r->left = fabsf(a) < 1 ? 0 : clampf(roundf(a * 2) / 2, -30, 400);
        }
        r->pad = clampf(pad, 0, 7),
        r->side = side < 1e8f ? clampf(side - .6f, 1.5f, 9)
                              : 5;  // a hair more room: other programs measure words a little wider
        m->trows = 0;
        if (d->np && d->p[d->np - 1]->a.tbl) {  // two tables below each other
            struct para *p = rp_new(d, S_NORMAL);
            float free_ = m->above ? clampf(k->y0 - m->above->y1, 2, 60) : 8;
            p->a.line = 1, p->a.before = p->a.after = 0;
            p->r[0].a.size = CLAMP((int)(free_ / 1.15f * 2), 4, 60);
            rd_push(d, p);
        } else if (d->np && m->above) d->p[d->np - 1]->a.after = clampf(roundf(k->y0 - m->above->y1 - 1), 0, 60);
        if (m->fresh && m->page > 0) {  // tables cannot start a page: an empty line does
            struct para *p = rp_new(d, S_NORMAL);
            p->a.page_break = 1, p->a.line = 1, p->a.before = p->a.after = 0;
            p->r[0].a.size = 4;
            rd_push(d, p);
        }
        m->fresh = false;
    }
    struct pbcell **v = malloc((t->nc + 1) * sizeof(*v));
    if (!v) abort();
    for (int i = 0; i < t->nc; i++) v[i] = &t->c[i];
    qsort(v, t->nc, sizeof(*v), by_place);
    pad = rd_table(d, id) ? rd_table(d, id)->pad : 2;
    float size = m->size;
    int lst = m->lst, deep = m->deep, was[9];
    memcpy(was, m->was, sizeof(was));
    for (int r = from; r < t->rows; r++)
        for (int c = 0; c < cols; c++) {
            const struct pbcell *q = NULL;
            bool below = false;
            for (int i = 0; i < t->nc && !q; i++) {
                const struct pbcell *z = v[i];
                if (c < z->col || c >= z->col + MAX(z->span, 1) || r < z->row || r >= z->row + MAX(z->down, 1))
                    continue;
                q = z, below = r > z->row;
            }
            if (q && c != q->col) continue;
            struct pattr a = { .tbl = id,
                .row = base + r - from,
                .col = c,
                .span = q ? CLAMP(q->span, 1, cols - c) : 1,
                .vjoin = below,
                .head = !base && t->head && !r,
                .line = 1 };
            a.shade = q ? shade_of(q->shade) : 0;
            float real = t->y[r + 1] - t->y[r], up = 0;
            if (m->back || ((t->lines || real > 30) && real > tall[r] + 2 * pad + 1.2f))
                a.high = CLAMP((int)(real * 2 - .5f), 0, 4000);
            if (q && !below && q->nb) {  // where the text stands in it
                float to_ = t->y[MIN(r + MAX(q->down, 1), t->rows)], dn = to_ - pad - q->b[q->nb - 1].y1;
                up = q->b[0].y0 - t->y[r] - pad;
                if (up > 1.5f && fabsf(up - dn) < MAX(3, .12f * (up + dn))) a.va = VC_MIDDLE, up = 0;
                else if (up > 3 && dn < 2) a.va = VC_BOTTOM, up = 0;
                else if (up < 2) up = 0;
            }
            int had = d->np;
            if (q && !below) {
                float x = 0;
                for (int z = c; z < c + a.span; z++) x += t->x[z + 1] - t->x[z];
                m->lst = -1;
                for (int z = 0; z < q->nb; z++) {
                    const struct pblock *b = &q->b[z];
                    m->size = z;
                    if (b->kind == PB_PARA && b->p->n + strlen(b->p->mark))
                        para_in(m, b, &a, a.shade ? a.shade : m->back);
                    else if (b->kind == PB_PICTURE && m->pictures) picture_in(m, b, &a, MAX(8, x - 4));
                }
                if (up > 0 && d->np > had) d->p[had]->a.before = clampf(roundf(up * 2) / 2, 0, 400);
            }
            if (d->np == had) {
                struct para *p = rp_new(d, S_NORMAL);
                p->a = a;
                p->r[0].a.size = CLAMP((int)MIN(m->b->body * 2, (real - 2 * pad) / 1.25f * 2), 2, 24);
                rd_push(d, p);
            }
        }
    free(tall);
    m->size = size, m->lst = lst, m->deep = deep;
    memcpy(m->was, was, sizeof(was));
    free(v);
    // columns that do not fit into the model: their words go into the last one
    if (t->cols > cols)
        for (int i = 0; i < t->nc; i++)
            if (t->c[i].col >= cols && t->c[i].row >= from) {
                char *w = cell_words(&t->c[i]);
                for (int p = d->np - 1; p >= 0 && d->p[p]->a.tbl == id; p--)
                    if (d->p[p]->a.row == base + t->c[i].row - from && d->p[p]->a.col == cols - 1) {
                        int n = strlen(w);
                        while (n && w[n - 1] == '\n') n--;
                        if (n) rp_add(d->p[p], "\t", 1, d->p[p]->r[0].a), rp_add(d->p[p], w, n, d->p[p]->r[0].a);
                        break;
                    }
                free(w);
            }
    if (!base) free(m->thead), m->thead = head;
    else free(head);
    if (!(m->tx = realloc(m->tx, (t->cols + 1) * sizeof(float)))) abort();
    memcpy(m->tx, t->x, (t->cols + 1) * sizeof(float));
    m->table = id, m->tcols = t->cols, m->trows = base + t->rows - from;
}

static void rule_in(struct make *m, const struct pblock *k) {
    struct rdoc *d = m->d;
    float room = m->g->w - m->b->left - m->b->right;
    if (k->x1 - k->x0 < .5f * room || (d->np && d->p[d->np - 1]->a.rule)) return;
    struct para *p = rp_new(d, S_NORMAL);
    p->a = (struct pattr){ .rule = 1, .line = 1 };
    p->r[0].a.size = 2;
    p->a.before = m->above ? clampf(roundf(k->y0 - m->above->y1 - 1), 0, 60) : 0;
    if (m->fresh) p->a.page_break = m->page > 0, m->fresh = false;
    rd_push(d, p);
}

static struct para *d_last(const struct make *m) { return m->d->np ? m->d->p[m->d->np - 1] : NULL; }

static void page_in(struct make *m, const struct pbpage *g, int from, int to) {
    const struct pbbook *b = m->b;
    m->g = g;
    // the page before had room for more: this one starts because somebody wanted it
    m->fresh = m->page > 0 && to > from && m->low < g->h - b->bottom - MAX(54, .09f * g->h);
    m->above = NULL, m->size = 0, m->pic = -1;
    float low = 0;
    bool table = false;
    for (int i = from; i < to; i++) {
        const struct pblock *k = &g->b[i];
        bool was = table;
        if (k->kind != PB_TABLE && k->kind != PB_RULE) m->since++;
        bool foot = i + 1 == to && k->kind == PB_PARA && k->p->lines == 1 && k->y0 > .9f * g->h &&
            k->y0 - low > 40;  // a note at the foot does not fill the page
        if (!foot) low = MAX(low, k->y1);
        if (k->kind == PB_PARA) para_in(m, k, NULL, 0), table = false;
        else if (k->kind == PB_TABLE) table_in(m, k), table = true, m->since++;
        else if (k->kind == PB_PICTURE && m->pictures) picture_in(m, k, NULL, g->w - b->left - b->right), table = false;
        else if (k->kind == PB_RULE) rule_in(m, k), table = was;
        if (k->kind == PB_PICTURE && !m->pictures) continue;
        if (k->kind == PB_RULE && !(d_last(m) && d_last(m)->a.rule)) continue;
        m->above = k, m->size = k->kind == PB_PARA ? k->p->size : 0;
    }
    if (to > from) m->low = low;
    if (!table) m->table = 0;
    if (g->scan) m->scans++;
}

// ---- which paragraphs are headings
static void plain_words(const char *s, int n, char *o, int most) {  // only letters and digits, small
    int k = 0;
    for (int i = 0; i < n && k + 1 < most; i++)
        if ((u8)s[i] >= 0x80 || isalnum((u8)s[i])) o[k++] = tolower((u8)s[i]);
    o[k] = 0;
}

static bool title_is(const char *text, const char *want) {  // the same, or a number is in front of it in one of them
    int a = strlen(text), b = strlen(want), c = MIN(a, b);
    if (c < 2 || strcmp(text + a - c, want + b - c)) return false;
    const char *more = a > b ? text : want;
    for (int i = 0; i < MAX(a, b) - c; i++)
        if (!isdigit((u8)more[i]) && !strchr("ivxabc", more[i])) return false;
    return MAX(a, b) - c < 9;
}

static void style_for(struct make *m, int i, int style) {
    struct para *p = m->d->p[m->f[i].p];
    p->a.style = style;
}

struct class {
    float size;
    bool bold;
    u32 rgb;
    int n, letters, first, last, style;
};

static void headings(struct make *m) {
    struct rdoc *d = m->d;
    const struct pbbook *b = m->b;
    float body = b->body;
    int found = 0, all = 0, start = 0;
    for (int i = 0; i < m->nf; i++) all += m->f[i].letters;
    bool *may = calloc(m->nf + 1, 1);
    struct class c[24] = { 0 };
    int *of = calloc(m->nf + 1, sizeof(int)), nc = 0;
    if (!may || !of) abort();
    for (int i = 0; i < m->nf; i++) {
        const struct facts *f = &m->f[i];
        const struct para *p = d->p[f->p];
        if (p->a.list || !f->letters || f->letters > 170 || f->lines > 4 || f->mono) continue;
        if (f->size >= body * 1.1f) may[i] = true;
        else if (f->bold && f->size >= body * .97f && f->letters <= 110 && f->letters > 2 && f->lines <= 2 &&
            !strchr(".,;", p->s[p->n - 1]) && p->a.align != A_RIGHT)
            may[i] = i + 1 < m->nf ? !m->f[i + 1].bold && m->f[i + 1].size <= f->size + .3f : f->p + 1 < d->np;
    }
    // the table of contents of the file knows them
    if (b->ncont > 1) {
        char x[400], y[400];
        int top = 99, tops = 0, from = 0;
        for (int i = 0; i < b->ncont; i++) top = MIN(top, b->cont[i].level);
        for (int i = 0; i < b->ncont; i++) tops += b->cont[i].level == top;
        for (int k = 0; k < b->ncont; k++) {
            const struct pbhead *h = &b->cont[k];
            plain_words(h->text, strlen(h->text), x, sizeof(x));
            for (int i = from; i < m->nf; i++) {
                const struct facts *f = &m->f[i];
                if (f->page < h->page - start - 1) continue;
                if (f->page > h->page - start + 1 + b->spread) break;
                if (f->letters > 260 || d->p[f->p]->a.style) continue;
                plain_words(d->p[f->p]->s, d->p[f->p]->n, y, sizeof(y));
                if (!title_is(y, x)) continue;
                int l = h->level - top + 1 - (tops == 1 && !k && b->ncont > 2);
                if (!l) style_for(m, i, S_TITLE);
                else if (l < 5) style_for(m, i, S_H1 + l - 1), d->p[f->p]->a.list = 0;
                may[i] = false, found++, from = i + 1;
                break;
            }
        }
        if (found * 3 >= b->ncont && found > 1)  // whatever else is large has a reason of its own
            for (int i = 0; i < m->nf; i++)
                if (m->f[i].page > 0) may[i] = false;
    }
    for (int i = 0; i < m->nf; i++) {
        of[i] = -1;
        if (!may[i]) continue;
        const struct facts *f = &m->f[i];
        int k = 0;
        while (k < nc && !(fabsf(c[k].size - f->size) < .6f && c[k].bold == f->bold)) k++;
        if (k == nc) {
            if (nc == LEN(c)) continue;
            c[nc++] = (struct class){ .size = f->size, .bold = f->bold, .rgb = f->rgb, .first = i };
        }
        c[k].n++, c[k].letters += f->letters, c[k].last = i, of[i] = k;
    }
    // the title: larger than everything else, and only on the first page
    int big = -1;
    for (int k = 0; k < nc; k++)
        if (big < 0 || c[k].size > c[big].size + .5f) big = k;
    if (big >= 0 && !found && c[big].n <= 3 && c[big].size >= body * 1.15f && m->f[c[big].first].page == 0 &&
        m->f[c[big].last].page == 0 && c[big].last - c[big].first < 3 && c[big].first < 8) {
        bool others = nc > 1 || c[big].first == 0;
        if (others) {
            c[big].style = S_TITLE;
            int next = c[big].last + 1;
            // the line below it
            if (next < m->nf && of[next] >= 0 && of[next] != big && c[of[next]].n == 1 && m->f[next].page == 0)
                c[of[next]].style = S_SUBTITLE;
        }
    }
    int level = 0;
    for (;;) {  // from the largest to the smallest
        int k = -1;
        for (int i = 0; i < nc; i++)
            if (!c[i].style &&
                (k < 0 || c[i].size > c[k].size + .1f ||
                    (fabsf(c[i].size - c[k].size) <= .1f && c[i].bold && !c[k].bold)))
                k = i;
        if (k < 0) break;
        c[k].style = -1;
        if (found || level == 4 || c[k].letters > .3f * all + 40) continue;
        c[k].style = S_H1 + level++;
    }
    for (int i = 0; i < m->nf; i++)
        if (of[i] >= 0 && c[of[i]].style > 0 && !d->p[m->f[i].p]->a.style) style_for(m, i, c[of[i]].style);
    free(may), free(of);
}

static bool word_no(const char *s, int n) {  // "Figure 3", "Table 2:"
    static const char *const W[] = { "Figure ", "Fig. ", "Fig ", "FIG. ", "FIGURE ", "Table ", "TABLE ", "Tab. ",
        "Abbildung ", "Abb. ", "Tabelle ", "Chart ", "Exhibit ", "Listing " };
    for (int i = 0; i < LEN(W); i++) {
        int k = strlen(W[i]);
        if (n > k && !strncmp(s, W[i], k)) return isdigit((u8)s[k]) || strchr("IVXA", s[k]);
    }
    return false;
}

static void styles(struct make *m) {  // the styles look like the paragraphs that have them
    struct rdoc *d = m->d;
    const struct pbbook *b = m->b;
    int font = rd_font(d, face(b->face, b->kind));
    float line_ = b->lead > .9f && b->lead < 2.6f ? clampf(b->lead / pb_natural(d->font[font], b->kind), .8f, 2) : 1.1f;
    for (int i = 0; i < d->nst; i++)
        if (i != S_CODE) d->st[i].c.font = font;
    d->st[S_CODE].c.font = rd_font(d, "Courier New");
    // most paragraphs have so much room above them
    int many[80] = { 0 }, best = 0;
    for (int i = 0; i < m->nf; i++) {
        const struct facts *f = &m->f[i];
        const struct para *p = d->p[f->p];
        if (!p->a.style && !p->a.list && fabsf(f->size - b->body) < .6f && !p->a.page_break)
            many[CLAMP((int)(p->a.before * 2), 0, 79)]++;
    }
    for (int i = 1; i < 80; i++)
        if (many[i] > many[best]) best = i;
    struct rstyle *n = &d->st[S_NORMAL];
    n->c.size = CLAMP((int)(b->body * 2 + .5f), 8, 96);
    n->c.col = 0;
    n->p.line = roundf(line_ * 50) / 50, n->p.after = 0, n->p.before = best / 2.f;
    for (int i = 0; i < m->nf; i++) {
        struct para *p = d->p[m->f[i].p];
        if (!p->a.style && word_no(p->s, p->n) && m->f[i].letters < 400) {
            struct para *u = m->f[i].p ? d->p[m->f[i].p - 1] : NULL,
                        *v = m->f[i].p + 1 < d->np ? d->p[m->f[i].p + 1] : NULL;
            bool by = false;
            for (int r = 0; u && r < u->nr; r++) by |= u->r[r].a.pic != 0;
            for (int r = 0; v && r < v->nr; r++) by |= v->r[r].a.pic != 0;
            if (by || (u && u->a.tbl) || (v && v->a.tbl)) p->a.style = S_CAPTION;
        } else if (!p->a.style && m->f[i].mono && b->kind != 2 && !p->a.list) p->a.style = S_CODE;
    }
    for (int s = S_TITLE; s <= S_CAPTION; s++) {
        struct para *p = NULL;
        for (int i = 0; i < m->nf && !(p && !p->a.page_break); i++)
            if (d->p[m->f[i].p]->a.style == s) p = d->p[m->f[i].p];
        if (!p || !p->nr) {  // not used: goes with the others
            if (s == S_CODE || s == S_CAPTION || s == S_QUOTE)
                d->st[s].c.size = CLAMP(n->c.size - (s == S_QUOTE ? 0 : 3), 8, 96);
            continue;
        }
        struct cattr a = p->r[0].a;
        a.link = a.pic = a.hi = 0;
        d->st[s].c = a;
        float left = d->st[s].p.left;
        d->st[s].p = (struct pattr){ .align = p->a.align,
            .before = p->a.before,
            .after = p->a.after,
            .line = p->a.line,
            .left = s == S_CODE ? p->a.left : left,
            .shade = p->a.shade };
        if (s != S_CODE) d->st[s].p.left = 0;
    }
}

static bool good_title(const char *s) {  // programs write all kinds of things there
    static const char *const BAD[] = { "untitled", "microsoft word", "microsoft powerpoint", "microsoft excel",
        "document", "powerpoint presentation", "print", "slide 1", "title" };
    if (strlen(s) < 3) return false;
    for (int i = 0; i < LEN(BAD); i++)
        if (!strncasecmp(s, BAD[i], strlen(BAD[i])) && (i == 1 || i == 2 || i == 3 || strlen(s) <= strlen(BAD[i]) + 3))
            return false;
    const char *dot = strrchr(s, '.');
    return !(dot && strlen(dot) < 6 && !strchr(dot, ' ') && strlen(dot) > 2) && !strchr(s, '\\') && !strchr(s, '/');
}

static void named(const struct pbbook *b, const char *path, char *title, int n, char *author, int an) {
    snprintf(title, n, "%s", good_title(b->title) ? b->title : base_name(path));
    char *dot = strrchr(title, '.');
    if (!good_title(b->title) && dot && dot > title) *dot = 0;
    snprintf(author, an, "%s", b->author);
}

static void scan_note(int n, int all) {
    if (n)
        cv_note(n == all ? (n == 1 ? "The page is a picture without text: its words cannot be read"
                                   : "The pages are pictures without text (a scan): their words cannot be read")
                : n == 1 ? "One page is a picture without text: its words cannot be read"
                         : "%d pages are pictures without text (scans): their words cannot be read",
            n);
}

struct rdoc *pdf_doc(const char *path, const struct cvopt *o, int what, char *err, int n) {
    struct pbfile *f = pb_open(path, o->pw, o->from, o->to, true, err, n);
    if (!f) return NULL;
    struct rdoc *d = rd_new();
    int all = f->to - f->from;
    f->dpi = o->dpi;
    if (o->exact && what & PD_PICTURES) {  // every page as it is, as a picture
        for (int i = 0; i < all; i++) {
            struct pbpage *g = pb_page(f, f->from + i, NULL, PBW_WHOLE);
            cv_part(.75f * (i + 1) / all);
            if (!i) d->pw = g->w > 10 ? g->w : 595, d->ph = g->h > 10 ? g->h : 842, d->ml = d->mr = d->mt = d->mb = 0;
            if (g->nb && g->b[0].pic) {
                float q = MIN(1, MIN((d->pw - 1) / g->w, (d->ph - 12) / g->h));
                int k = rd_pic(d, g->b[0].pic->data, g->b[0].pic->n, g->b[0].pic->ext, g->w * q, g->h * q);
                struct para *p = rp_new(d, S_NORMAL);
                struct cattr a = p->r[0].a;
                a.pic = k;
                if (k) rp_add(p, "\xEF\xBF\xBC", 3, a);
                p->a = (struct pattr){ .align = A_CENTER, .line = 1, .page_break = i > 0 };
                rd_push(d, p);
            }
            pb_page_free(g);
        }
        pb_close(f);
        snprintf(d->title, sizeof(d->title), "%s", base_name(path));
        char *dot = strrchr(d->title, '.');
        if (dot && dot > d->title) *dot = 0;
        rd_ready(d);
        cv_note("The pages are pictures: they look the same, but their words cannot be changed");
        return d;
    }
    struct pbbook *b = pb_survey(f);
    struct make m = { .d = d, .b = b, .pictures = what & PD_PICTURES, .open = -1, .lst = -1, .pic = -1 };
    d->pw = b->w, d->ph = b->h, d->ml = b->left, d->mr = b->right, d->mt = b->top, d->mb = b->bottom;
    for (int i = 0; i < all; i++) {
        struct pbpage *g =
            pb_page(f, f->from + i, b, (what & PD_PICTURES ? PBW_PICTURES : 0) | (what & PD_TABLES ? PBW_TABLES : 0));
        page_in(&m, g, 0, g->half ? g->half : g->nb), m.page++;
        if (g->half) page_in(&m, g, g->half, g->nb), m.page++;
        pb_page_free(g);
        cv_part(.12f + .65f * (i + 1) / all);
    }
    for (int i = 0; i < b->ncont; i++) b->cont[i].page = (b->cont[i].page - f->from) * (b->spread ? 2 : 1);
    headings(&m);
    styles(&m);
    if (b->head && *b->head) snprintf(d->head, sizeof(d->head), "%s", b->head);
    if (b->foot && *b->foot) snprintf(d->foot, sizeof(d->foot), "%s", b->foot);
    named(b, path, d->title, sizeof(d->title), d->author, sizeof(d->author));
    scan_note(m.scans, all);
    free(m.f), free(m.tx), free(m.thead);
    pb_book_free(b);
    pb_close(f);
    rd_ready(d);
    return d;
}

// ---- slides
// -------------------------------------------------------------------------------------------------------------
struct pictures {  // the same one on many slides is stored once
    struct {
        u64 key;
        size_t n;
        struct pict *p;
    } *v;
    int n;
};

static struct pict *pict_of(struct pictures *s, const struct pbpic *q) {
    u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < q->n; i++) h = (h ^ q->data[i]) * 1099511628211ull;
    for (int i = 0; i < s->n; i++)
        if (s->v[i].key == h && s->v[i].n == q->n) return s->v[i].p->ref++, s->v[i].p;
    struct pict *p = pict_new(q->data, q->n, q->ext);
    if (!p) return NULL;
    if (!(s->v = realloc(s->v, (s->n + 1) * sizeof(*s->v)))) abort();
    s->v[s->n].key = h, s->v[s->n].n = q->n, s->v[s->n++].p = p;
    p->ref++;
    return p;
}

static void plain_design(struct deck *k, const char *font) {  // white, black, nothing on it
    struct design *z = k->dz;
    z->bg = RGB(0xFFFFFF), z->ink = RGB(0x000000), z->bg2 = RGB(0xEEF1F5), z->ink2 = RGB(0x44546A), z->dark = false;
    snprintf(z->name, sizeof(z->name), "Plain");
    snprintf(z->head, sizeof(z->head), "%s", font), snprintf(z->body, sizeof(z->body), "%s", font);
    for (int i = 0; i < z->nl; i++) {
        struct layout *l = &z->l[i];
        pict_free(l->bg.pic);
        l->bg = (struct bground){ .a = z->bg }, l->ink = z->ink;
        int n = 0;
        for (int j = 0; j < l->n; j++) {
            struct obj *o = l->o[j];
            if (!o->role) {
                obj_free(o);
                continue;
            }
            l->o[n++] = o;
            if (!o->t) continue;
            struct cattr *c = &o->t->st[0].c;
            c->font = rd_font(o->t, font), c->col = 0, c->fl &= ~C_BOLD;
            o->t->ink = z->ink;
            for (int p = 0; p < o->t->np; p++)
                for (int r = 0; r < o->t->p[p]->nr; r++)
                    o->t->p[p]->r[r].a.font = c->font, o->t->p[p]->r[r].a.col = 0, o->t->p[p]->r[r].a.fl &= ~C_BOLD;
        }
        l->n = n;
    }
}

static color seen(u32 rgb, float a) { return (color)(CLAMP((int)(a * 255 + .5f), 0, 255)) << 24 | (rgb & 0xFFFFFF); }

// what a path is, for programs that know a few shapes: SH_PATH when it is none of them
static int known_shape(const struct pbshape *s, float *round) {
    const float *b = s->b, *v = s->xy;
    float lx = b[2] - b[0], ly = b[3] - b[1], e = MAX(.6f, .004f * MAX(lx, ly));
    int n = s->n, curves = 0, lines = 0;
    if (n && s->op[n - 1] == 'Z') n--;
    if (n < 4 || n > 10 || s->op[0] != 'M' || lx < 1 || ly < 1) return SH_PATH;
    float x[12][2];
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (i && s->op[i] == 'M') return SH_PATH;
        if (s->op[i] == 'C') curves++, v += 4;
        else if (i) lines++;
        x[k][0] = v[0], x[k++][1] = v[1], v += 2;
    }
#define ON(p, q) (fabsf((p) - (q)) < e)
    int corners = 0, middles = 0, edges = 0;
    float r = 0;
    for (int i = 0; i < k; i++) {
        bool sx = ON(x[i][0], b[0]) || ON(x[i][0], b[2]), sy = ON(x[i][1], b[1]) || ON(x[i][1], b[3]);
        bool cx = ON(x[i][0], (b[0] + b[2]) / 2), cy = ON(x[i][1], (b[1] + b[3]) / 2);
        corners += sx && sy, middles += (sx && cy) || (sy && cx), edges += sx || sy;
        if (sx != sy) r = MAX(r, sx ? MIN(x[i][1] - b[1], b[3] - x[i][1]) : MIN(x[i][0] - b[0], b[2] - x[i][0]));
    }
#undef ON
    if (!curves && corners == k && (k == 4 || k == 5)) {
        for (int i = 1; i < 4; i++)  // around, not across
            if (fabsf(x[i][0] - x[i - 1][0]) > e && fabsf(x[i][1] - x[i - 1][1]) > e) return SH_PATH;
        return SH_RECT;
    }
    if (curves == 4 && !lines && middles == k) return SH_ELLIPSE;
    if (curves == 4 && edges == k && !corners && r < .51f * MIN(lx, ly) + e) {
        *round = clampf(r / MIN(lx, ly), 0, .5f);
        for (int i = 0; i < k; i++) {  // the same at all corners
            float d = MIN(MIN(x[i][0] - b[0], b[2] - x[i][0]), 1e9f), g = MIN(x[i][1] - b[1], b[3] - x[i][1]),
                  q = MAX(d, g);
            if (q < r - e && q > e) return SH_PATH;
        }
        return SH_ROUND;
    }
    return SH_PATH;
}

static struct obj *shape_obj(const struct pbshape *s) {
    struct obj *o;
    const float *b = s->b;
    if (s->n == 2 && s->nxy == 4 && s->stroke) {
        o = obj_new(OB_LINE);
        line_set(o, s->xy);
    } else {
        o = obj_new(OB_BOX);
        float r = 0;
        o->shape = known_shape(s, &r);
        memcpy(o->adj, SHAPES[o->shape].a, sizeof(o->adj));
        if (o->shape == SH_ROUND) o->adj[0] = r;
        o->x = b[0], o->y = b[1], o->w = MAX(b[2] - b[0], .1f), o->h = MAX(b[3] - b[1], .1f);
        if (o->shape == SH_PATH) {
            o->path = path_new();
            const float *v = s->xy;
            for (int i = 0; i < s->n; i++) {
                float p[6];
                int k = s->op[i] == 'C' ? 6 : s->op[i] == 'Z' ? 0 : 2;
                for (int j = 0; j < k; j++) p[j] = (v[j] - b[j & 1]) / (j & 1 ? o->h : o->w);
                path_add(o->path, s->op[i], p), v += k;
            }
        }
        if (s->fill) o->fill = seen(s->rgb, s->fa);
    }
    o->lw = s->stroke ? s->w : 0;
    if (s->stroke) o->line = seen(s->srgb, s->sa), o->dash = s->dash == 2 ? DA_DOT : s->dash ? DA_DASH : DA_SOLID;
    return o;
}

struct textbox {  // the paragraphs a..b-1 of the page
    int a, b, in;
    float x0, y0, x1, y1, size;
    int letters, lines;
    bool shared;  // there are other texts in its shape
};

static float under(float line_) {
    return line_ < 1 ? .24f * line_ : .2f;
}  // the part of a line below the letters, 1 = their size

static struct rdoc *box_doc(
    struct make *m, const struct pbpage *g, const struct textbox *q, float left, bool *wraps, int *align) {
    struct rdoc *t = box_text(m->b->face[0] ? m->b->face : "Arial", q->size, 0, 0, A_LEFT, 0, 1);
    rp_free(t->p[0]), t->np = 0;
    t->ink = RGB(0x000000), t->pw = MAX(q->x1 - q->x0, 20) + 400;
    struct facts *f = m->f;
    int cf = m->cf;
    *m =
        (struct make){ .d = t, .b = m->b, .g = g, .open = -1, .lst = -1, .pic = -1, .back = m->back, .f = f, .cf = cf };
    *wraps = false, *align = -1;
    float base = 0, deep = 0;  // of the line above; what is below it in its line
    u32 mark = 0;
    for (int i = q->a; i < q->b; i++) {
        const struct pbpara *l = g->b[i].p;
        if (*l->mark && t->step == 22 && l->text - l->x0 > 4) t->step = clampf(l->text - l->x0, 8, 90);
        if (*l->mark && !mark && l->nr && l->mrgb != l->r[0].rgb) mark = RGB(l->mrgb);
    }
    t->mark = mark;
    for (int i = q->a; i < q->b; i++) {
        const struct pblock *k = &g->b[i];
        const struct pbpara *p = k->p;
        m->open = -1, m->nf = 0;
        int had = t->np;
        para_in(m, k, NULL, m->back);
        if (t->np == had) continue;
        struct para *n = t->p[t->np - 1];
        n->a.shade = 0;
        n->a.page_break = 0;
        n->a.before = 0;
        if (i > q->a) {
            float room = p->b0 - base - deep - (1.2f * n->a.line - under(n->a.line)) * p->size;
            if (room < -.5f && p->lines < 2) n->a.line = clampf((p->b0 - base - deep) / (.96f * p->size), .5f, .99f);
            n->a.before = clampf(roundf(room * 2) / 2, 0, 300);
        }
        base = p->b1, deep = under(n->a.line) * p->size;
        if (!n->a.list) n->a.left = MAX(0, n->a.left - left);
        if (n->a.align == A_JUSTIFY && p->lines < 3) n->a.align = A_LEFT;
        *wraps |= p->lines > 1 || n->a.align == A_JUSTIFY;
        for (int z = 0; z < n->n; z++) *wraps |= n->s[z] == '\t';
        if (*align < 0) *align = n->a.align == A_JUSTIFY ? A_LEFT : n->a.align;
        m->above = k;
    }
    m->above = NULL;
    if (!t->np) rd_push(t, rp_new(t, 0));
    rd_ready(t);
    return t;
}

// the paper of the slide, or what is below a place: letters keep their colour everywhere, so this only has to be dark
#define ON_ALL RGB(0x202020)

static void page_slide(struct deck *k, struct make *m, const struct pbpage *g, struct pictures *pics) {
    struct slide *s = slide_new(k, 7);
    s->own_bg = true;
    s->bg = (struct bground){ .a = RGB(g->paper ? g->paper & 0xFFFFFF : 0xFFFFFF) };
    if (!g->nsh && g->nb == 1 && g->b[0].kind == PB_PICTURE && g->b[0].pic) {  // nothing but a picture
        s->bg = (struct bground){ .a = RGB(0xFFFFFF), .pic = pict_of(pics, g->b[0].pic) };
        slide_put(k, k->ns, s);
        return;
    }
    if (g->paper == 0 && g->nsh + g->nb) s->bg.a = RGB(0x000000);
    // texts: what is in the same flow is one box
    struct textbox *t = calloc(g->nb + 1, sizeof(*t));
    int nt = 0;
    if (!t) abort();
    for (int i = 0, j; i < g->nb; i = j) {
        j = i + 1;
        if (g->b[i].kind != PB_PARA) continue;
        while (j < g->nb && g->b[j].kind == PB_PARA && g->b[j].flow == g->b[i].flow &&
            g->b[j].p->turn == g->b[i].p->turn && !g->b[i].p->turn)
            j++;
        struct textbox *q = &t[nt++];
        *q = (struct textbox){ i, j, g->b[i].in, 1e9f, 1e9f, -1e9f, -1e9f };
        for (int a = i; a < j; a++) {
            const struct pbpara *p = g->b[a].p;
            q->x0 = MIN(q->x0, p->x0), q->y0 = MIN(q->y0, p->y0), q->x1 = MAX(q->x1, p->x1), q->y1 = MAX(q->y1, p->y1);
            q->size = MAX(q->size, p->size), q->letters += letters_of(p->s, p->n), q->lines += p->lines;
        }
        for (int a = 0; a + 1 < nt; a++)
            if (t[a].in && t[a].in == q->in) t[a].shared = q->shared = true;
    }
    // the title: the largest words in the upper half
    int title = -1;
    float next = 0;
    for (int i = 0; i < nt; i++)
        if (!g->b[t[i].a].p->turn && t[i].y0 < .5f * g->h && t[i].lines < 5 && t[i].letters > 1 && t[i].letters < 200 &&
            (title < 0 || t[i].size > t[title].size + .5f))
            title = i;
    for (int i = 0; i < nt; i++)
        if (i != title) next = MAX(next, t[i].letters > 40 || t[i].y0 < (title >= 0 ? t[title].y0 : 0) ? t[i].size : 0);
    if (title >= 0 && nt > 1 && t[title].size < 1.12f * next) title = -1;
    if (title >= 0) s->lay = 5;
    // shapes and pictures, with the text that lies in them
    for (int i = 0; i < g->nsh; i++) {
        const struct pbshape *q = &g->sh[i];
        float lx = q->b[2] - q->b[0], ly = q->b[3] - q->b[1];
        if (q->pic) {
            struct pict *p = pict_of(pics, q->pic);
            if (!p) continue;
            if (!s->n && !s->bg.pic && q->b[0] < 2 && q->b[1] < 2 && q->b[2] > g->w - 2 && q->b[3] > g->h - 2 &&
                fabsf((float)p->w / p->h - g->w / g->h) < .02f * g->w / g->h && strcmp(p->ext, "png")) {
                s->bg.pic = p;
                continue;
            }
            struct obj *o = obj_new(OB_PIC);
            o->pic = p, o->lw = 0;
            o->x = q->b[0], o->y = q->b[1], o->w = MAX(lx, .5f), o->h = MAX(ly, .5f);
            obj_add(s, o);
            continue;
        }
        struct obj *o = shape_obj(q);
        obj_add(s, o);
        if (o->kind != OB_BOX) continue;
        int only = -1;
        for (int a = 0; a < nt; a++)
            if (t[a].in == q->at && !t[a].shared && a != title) only = a;
        if (only < 0 || (o->shape == SH_PATH && t[only].size > .8f * ly)) continue;
        struct textbox *e = &t[only];
        struct rect r = shape_inner(o);
        float x0 = o->x + r.x, y0 = o->y + r.y, up, dn, ll = 1e9f;
        bool wraps;
        int align;
        for (int a = e->a; a < e->b; a++) ll = MIN(ll, g->b[a].p->left);
        struct rdoc *d = box_doc(m, g, e, ll < 1e8f ? ll : 0, &wraps, &align);
        up = e->y0 - y0, dn = y0 + r.h - e->y1;
        o->t = d, o->nowrap = !wraps;
        o->va = fabsf(up - dn) < MAX(4, .16f * r.h) ? VA_M : up < dn ? VA_T : VA_B;
        o->mt = o->va == VA_T ? MAX(0, up - .1f * e->size) : 0, o->mb = o->va == VA_B ? MAX(0, dn - .05f * e->size) : 0;
        float l = MAX(0, e->x0 - x0), z = MAX(0, x0 + r.w - e->x1);
        o->ml = align == A_LEFT ? l : align == A_CENTER ? MAX(0, MIN(l, z) - .03f * (e->x1 - e->x0) - 1) : 0;
        o->mr = align == A_RIGHT ? z : align == A_CENTER ? o->ml : MAX(0, z - .03f * (e->x1 - e->x0) - 2);
        e->in = -1;  // done
    }
    // tables, and all other texts on top
    for (int i = 0; i < g->nb; i++) {
        struct pblock *q = &g->b[i];
        if (q->kind != PB_TABLE || !q->t) continue;
        struct obj *o = obj_new(OB_TABLE);
        o->t = box_text(m->b->face[0] ? m->b->face : "Arial", MIN(m->b->body, 18), 0, 0, A_LEFT, 0, 1);
        rp_free(o->t->p[0]), o->t->np = 0;
        o->t->ink = RGB(0x000000), o->t->only_table = true;
        struct facts *f = m->f;
        int cf = m->cf;
        *m = (struct make){
            .d = o->t, .b = m->b, .g = g, .open = -1, .lst = -1, .pic = -1, .back = m->back, .f = f, .cf = cf
        };
        table_in(m, q);
        free(m->tx), free(m->thead), m->tx = NULL, m->thead = NULL, m->table = 0;
        if (!o->t->np) {
            obj_free(o);
            continue;
        }
        o->ml = o->mr = o->mt = o->mb = 0, o->lw = 0;
        o->x = q->t->x[0], o->y = q->t->y[0], o->w = q->t->x[q->t->cols] - o->x;
        for (int r = 0; r < o->t->ntb; r++) o->t->tb[r].left = 0, o->t->tb[r].at = 0;
        rd_ready(o->t);
        o->t->pw = o->w;
        rd_layout(o->t);
        o->h = o->t->height;
        obj_add(s, o);
    }
    const struct layout *l = lay_of(k, s);
    for (int i = 0; i < nt; i++) {
        struct textbox *e = &t[i];
        if (e->in < 0) continue;
        const struct pbpara *p = g->b[e->a].p;
        float ll = 1e9f;
        bool wraps;
        int align;
        for (int a = e->a; a < e->b; a++)
            ll = MIN(ll, g->b[a].p->left + (g->b[a].p->first < 0 && !*g->b[a].p->mark ? g->b[a].p->first : 0));
        struct obj *o = NULL;
        for (int a = 0; i == title && a < l->n && !o; a++)
            if (l->o[a]->role == RO_TITLE) o = obj_copy(l->o[a]);
        if (o) rd_free(o->t);
        else o = obj_new(OB_BOX);
        o->own = true;
        o->t = box_doc(m, g, e, ll < 1e8f ? MAX(ll, 0) : 0, &wraps, &align);
        o->ml = o->mr = o->mt = o->mb = 0, o->lw = 0, o->fit = FIT_NONE, o->va = VA_T, o->nowrap = !wraps && !p->turn;
        float x0 = e->x0, x1 = e->x1, more = .025f * (x1 - x0) + 2, line_ = o->t->p[0]->a.line;
        for (int a = 0; a < o->t->np; a++)
            if (o->t->p[a]->a.align == A_JUSTIFY) more = .5f;  // both edges can be seen
        if (i == title && !wraps)
            more = .2f * (x1 - x0) + p->size;  // LibreOffice always wraps titles, and the font may be another one
        if (p->turn) {                         // the same box, turned around its middle
            bool side = p->turn & 1;
            float w = side ? e->y1 - e->y0 : x1 - x0, h = side ? x1 - x0 : e->y1 - e->y0;
            o->rot = p->turn == 1 ? 90 : p->turn == 3 ? 270 : 180;
            w += 4;
            o->w = w, o->h = h, o->x = (x0 + x1 - w) / 2, o->y = (e->y0 + e->y1 - h) / 2, o->va = VA_M,
            o->nowrap = p->lines < 2;
            obj_add(s, o);
            continue;
        }
        if (align == A_CENTER) x0 -= more, x1 += more;
        else if (align == A_RIGHT) x0 -= more * 2;
        else x1 += more * 2;
        float lo = 0, hi = g->w;  // up to what stands beside it
        for (int a = 0; a < g->nb; a++) {
            const struct pblock *b = &g->b[a];
            if ((a >= e->a && a < e->b) || b->y0 > e->y1 || b->y1 < e->y0) continue;
            if (b->x0 > e->x1 - 1) hi = MIN(hi, b->x0 - 1);
            if (b->x1 < e->x0 + 1) lo = MAX(lo, b->x1 + 1);
        }
        x0 = MAX(x0, MIN(e->x0 - .5f, lo)), x1 = MIN(x1, MAX(e->x1 + .5f, hi));
        o->x = x0, o->w = x1 - x0, o->y = p->b0 - (1.2f * line_ - under(line_)) * p->size,
        o->h = MAX(e->y1 - o->y + .1f * p->size, 4);
        obj_add(s, o);
    }
    free(t);
    slide_put(k, k->ns, s);
}

static void block_scale(struct pblock *b, float z, float dx, float dy) {
#define SX(v) ((v) = (v) * z + dx)
#define SY(v) ((v) = (v) * z + dy)
    SX(b->x0), SX(b->x1), SX(b->cx0), SX(b->cx1), SY(b->y0), SY(b->y1);
    if (b->p) {
        struct pbpara *p = b->p;
        SX(p->x0), SX(p->x1), SX(p->text), SY(p->y0), SY(p->y1), SY(p->b0), SY(p->b1);
        p->size *= z, p->lead *= z, p->left *= z, p->first *= z, p->right *= z, p->gap *= z;
        for (int i = 0; i < p->nr; i++) p->r[i].size *= z;
        for (int i = 0; i < p->ntab; i++) p->tab[i].at *= z;
    }
    if (!b->t) return;
    for (int i = 0; i <= b->t->cols; i++) SX(b->t->x[i]);
    for (int i = 0; i <= b->t->rows; i++) SY(b->t->y[i]);
    for (int i = 0; i < b->t->nc; i++)
        for (int k = 0; k < b->t->c[i].nb; k++) block_scale(&b->t->c[i].b[k], z, dx, dy);
}

static void page_scale(
    struct pbpage *g, float w, float h) {  // pages of another size: as large as they can be, in the middle
    float z = MIN(w / g->w, h / g->h), dx = (w - g->w * z) / 2, dy = (h - g->h * z) / 2;
    if (fabsf(z - 1) < .004f && fabsf(dx) < 1 && fabsf(dy) < 1) return;
    for (int i = 0; i < g->nb; i++) block_scale(&g->b[i], z, dx, dy);
    for (int i = 0; i < g->nsh; i++) {
        struct pbshape *s = &g->sh[i];
        for (int k = 0; k < s->nxy; k++) k & 1 ? SY(s->xy[k]) : SX(s->xy[k]);
        SX(s->b[0]), SX(s->b[2]), SY(s->b[1]), SY(s->b[3]), s->w *= z;
    }
    g->w = w, g->h = h;
#undef SX
#undef SY
}

struct deck *pdf_deck(const char *path, const struct cvopt *o, char *err, int n) {
    struct pbfile *f = pb_open(path, o->pw, o->from, o->to, true, err, n);
    if (!f) return NULL;
    f->dpi = o->dpi;
    int all = f->to - f->from, scans = 0;
    struct pbbook *b = pb_survey(f);
    struct deck *k = deck_new(0);
    struct pictures pics = { 0 };
    struct make m = { .b = b, .open = -1, .lst = -1, .pic = -1, .back = ON_ALL };
    plain_design(k, face(b->face, b->kind));
    float w = 0, h = 0;
    for (int i = 0; i < all; i++) {
        struct pbpage *g = pb_page(f, f->from + i, b, o->exact ? PBW_WHOLE : PBW_PICTURES | PBW_SLIDE);
        if (!i) {
            float z = g->w > 1 && g->h > 1 ? MIN(1, 4000 / MAX(g->w, g->h)) : 0;
            if (z > 0) z = MAX(z, 72 / MIN(g->w, g->h));
            w = z > 0 ? g->w * z : 960, h = z > 0 ? g->h * z : 540;
            deck_resize(k, w, h);
        }
        if (g->w > 1 && g->h > 1) page_scale(g, w, h);
        scans += g->scan;
        page_slide(k, &m, g, &pics);
        pb_page_free(g);
        cv_part(.12f + .65f * (i + 1) / all);
    }
    slide_drop(k, 0);  // the one that every new file has
    k->cur = 0;
    named(b, path, k->title, sizeof(k->title), k->author, sizeof(k->author));
    if (o->exact) cv_note("The slides are pictures: they look the same, but their words cannot be changed");
    else scan_note(scans, all);
    for (int i = 0; i < pics.n; i++) pict_free(pics.v[i].p);
    free(pics.v), free(m.f);
    pb_book_free(b);
    pb_close(f);
    deck_ready(k);
    return k;
}
