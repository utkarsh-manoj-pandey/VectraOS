// SPDX-License-Identifier: GPL-3.0-or-later
#include "rich.h"

enum { K_OTHER, K_TYPE, K_ERASE };
static const float PAD = 5, LIST_STEP = RD_STEP;  // inside table cells; per list level
#define PIC "\xEF\xBF\xBC"                        // U+FFFC stands for a picture

// ---- paragraphs ---------------------------------------------------------------------------------
static void stale(struct para *p) {
    free(p->l);
    p->l = NULL;
    p->nl = 0;
    p->lw = 0;
}

struct para *rp_new(const struct rdoc *d, int style) {
    struct para *p = calloc(1, sizeof(*p));
    if (style < 0 || style >= d->nst) style = 0;
    p->s = calloc(1, 1);
    p->r = malloc(sizeof(*p->r));
    p->nr = 1;
    p->r[0] = (struct crun){ 0, d->st[style].c };
    p->a = d->st[style].p;
    p->a.style = style;
    return p;
}

struct para *rp_copy(const struct para *q) {
    struct para *p = malloc(sizeof(*p));
    *p = *q;
    p->s = malloc(q->n + 1);
    memcpy(p->s, q->s, q->n + 1);
    p->r = malloc(q->nr * sizeof(*p->r));
    memcpy(p->r, q->r, q->nr * sizeof(*p->r));
    p->l = NULL;
    p->nl = 0;
    p->lw = 0;
    return p;
}

void rp_free(struct para *p) {
    if (p) {
        free(p->s);
        free(p->r);
        free(p->l);
        free(p);
    }
}

static bool same(struct cattr a, struct cattr b) { return !memcmp(&a, &b, sizeof(a)); }

static void tidy(struct para *p) {  // equal neighbours become one run; at least one run stays
    int k = 0;
    struct cattr first = p->nr ? p->r[0].a : (struct cattr){ 0 };
    for (int i = 0; i < p->nr; i++) {
        if (!p->r[i].n) continue;
        if (k && same(p->r[k - 1].a, p->r[i].a)) p->r[k - 1].n += p->r[i].n;
        else p->r[k++] = p->r[i];
    }
    if (!k) {
        p->r[0] = (struct crun){ 0, first };
        k = 1;
    }
    p->nr = k;
}

static void put_text(struct para *p, int at, const char *s, int n, struct cattr a) {
    if (n <= 0) {
        if (!p->n) p->r[0].a = a;
        return;
    }
    p->s = realloc(p->s, p->n + n + 1);
    memmove(p->s + at + n, p->s + at, p->n - at + 1);
    memcpy(p->s + at, s, n);
    p->n += n;
    p->r = realloc(p->r, (p->nr + 2) * sizeof(*p->r));
    int i = 0, left = at;
    while (i < p->nr && left > p->r[i].n) left -= p->r[i++].n;
    if (i == p->nr) {
        p->r[p->nr++] = (struct crun){ n, a };
        tidy(p);
        stale(p);
        return;
    }
    struct crun tail = { p->r[i].n - left, p->r[i].a };
    memmove(p->r + i + 3, p->r + i + 1, (p->nr - i - 1) * sizeof(*p->r));
    p->r[i].n = left;
    p->r[i + 1] = (struct crun){ n, a };
    p->r[i + 2] = tail;
    p->nr += 2;
    tidy(p);
    stale(p);
}

void rp_add(struct para *p, const char *s, int n, struct cattr a) {
    put_text(p, p->n, s, n < 0 ? (int)strlen(s) : n, a);
}

static void cut_text(struct para *p, int a, int b) {
    if (b <= a) return;
    memmove(p->s + a, p->s + b, p->n - b + 1);
    p->n -= b - a;
    int at = 0;
    for (int i = 0; i < p->nr; i++) {
        int n = p->r[i].n, x = MAX(a, at), y = MIN(b, at + n);
        if (y > x) p->r[i].n -= y - x;
        at += n;
    }
    tidy(p);
    stale(p);
}

void rp_cut(struct para *p, int a, int b) { cut_text(p, a, b); }

static void append(struct para *p, const struct para *q, int from) {
    int at = 0;
    for (int i = 0; i < q->nr; i++) {
        int a = MAX(from, at), b = at + q->r[i].n;
        if (b > a) rp_add(p, q->s + a, b - a, q->r[i].a);
        at = b;
    }
}

// of the letter that starts at byte i
static struct cattr run_at(const struct para *p, int i) {
    int at = 0;
    for (int k = 0; k < p->nr; k++) {
        at += p->r[k].n;
        if (i < at) return p->r[k].a;
    }
    return p->r[p->nr - 1].a;
}

static bool same_cell(const struct para *a, const struct para *b) {
    return a->a.tbl == b->a.tbl && (!a->a.tbl || (a->a.row == b->a.row && a->a.col == b->a.col));
}

void rp_cell(struct para *p, const struct pattr *a) {
    p->a.tbl = a->tbl;
    p->a.row = a->row;
    p->a.col = a->col;
    p->a.span = a->span;
    p->a.vjoin = a->vjoin;
    p->a.head = a->head;
    p->a.high = a->high;
    p->a.va = a->va;
    if (a->tbl) p->a.shade = a->shade;
}

static bool hidden(const struct para *p) { return p->a.tbl && p->a.vjoin; }  // its cell belongs to the one above

// ---- documents ----------------------------------------------------------------------------------
static void style(struct rdoc *d, const char *name, float size, int font, int fl, color col, float before, float after,
    float line_, int outline, int next) {
    struct rstyle *s = &d->st[d->nst++];
    memset(s, 0, sizeof(*s));
    strcpy(s->name, name);
    s->c = (struct cattr){ .size = size * 2, .font = font, .fl = fl, .col = col };
    s->p.before = before;
    s->p.after = after;
    s->p.line = line_;
    s->outline = outline;
    s->next = next;
}

struct rdoc *rd_new(void) {
    struct rdoc *d = calloc(1, sizeof(*d));
    d->pw = 595.3f;
    d->ph = 841.9f;
    d->ml = d->mr = 71;
    d->mt = d->mb = 71;
    d->gap = 18;
    d->tabs = 36;
    d->stale = true;
    rd_font(d, "Inter");
    rd_font(d, "Times New Roman");
    rd_font(d, "JetBrains Mono");
    style(d, "Normal", 11, 0, 0, 0, 0, 7, 1.2f, 0, 0);
    style(d, "Title", 26, 0, C_BOLD, 0, 0, 3, 1.1f, 0, S_SUBTITLE);
    style(d, "Subtitle", 14, 0, 0, RGB(0x667085), 0, 14, 1.15f, 0, 0);
    style(d, "Heading 1", 18, 0, C_BOLD, 0, 16, 5, 1.15f, 1, 0);
    style(d, "Heading 2", 14.5f, 0, C_BOLD, 0, 12, 4, 1.15f, 2, 0);
    style(d, "Heading 3", 12, 0, C_BOLD, 0, 10, 3, 1.15f, 3, 0);
    style(d, "Heading 4", 11, 0, C_BOLD | C_ITALIC, 0, 8, 3, 1.15f, 4, 0);
    style(d, "Quote", 11, 0, C_ITALIC, RGB(0x475467), 2, 9, 1.25f, 0, 0);
    struct pattr *q = &d->st[S_QUOTE].p;
    q->left = 18, q->edge = EDGE_LEFT, q->ewide = 10, q->eroom = 8, q->ecol = RGB(0xC5CAD6);
    style(d, "Code", 9.5f, 2, 0, 0, 0, 0, 1.2f, 0, S_CODE);
    d->st[S_CODE].p.left = d->st[S_CODE].p.right = 8;
    d->st[S_CODE].p.shade = RGB(0xF2F4F7);
    style(d, "Caption", 9, 0, C_ITALIC, RGB(0x667085), 2, 10, 1.15f, 0, 0);
    d->p = malloc(sizeof(*d->p));
    d->p[d->np++] = rp_new(d, 0);
    return d;
}

static void undo_free(struct rundo *u) {
    for (int i = 0; i < u->nold; i++) rp_free(u->old[i]);
    free(u->old);
    free(u->tb);
}

static void rb_free(struct rband *b) {
    for (int i = 0; i < b->np; i++) rp_free(b->p[i]);
    free(b->p);
    *b = (struct rband){ 0 };
}

void rd_free(struct rdoc *d) {
    if (!d) return;
    for (int i = 0; i < d->np; i++) rp_free(d->p[i]);
    for (int k = 0; k < 4; k++) rb_free(&d->band[k]);
    for (int i = 0; i < d->nu; i++) undo_free(&d->u[i]);
    for (int i = 0; i < d->nlink; i++) free(d->link[i]);
    for (int i = 0; i < d->npic; i++) {
        bool last = true;
        for (int k = i + 1; k < d->npic; k++)
            if (d->pic[k].data == d->pic[i].data) last = false;
        if (last) {
            pm_drop(d->pic[i].data);
            free(d->pic[i].data);
        }
        free(d->pic[i].src);
        free(d->pic[i].alt);
    }
    free(d->p);
    free(d->u);
    free(d->link);
    free(d->pic);
    free(d->tb);
    free(d->cell);
    free(d);
}

struct rdoc *rd_clone(const struct rdoc *o) {
    struct rdoc *d = malloc(sizeof(*d));
    *d = *o;
    d->p = malloc(MAX(1, o->np) * sizeof(*d->p));
    for (int i = 0; i < o->np; i++) {
        d->p[i] = rp_copy(o->p[i]);
        for (int k = 0; k < d->p[i]->nr; k++) d->p[i]->r[k].a.pic = 0;
    }
    d->link = malloc(MAX(1, o->nlink) * sizeof(*d->link));
    for (int i = 0; i < o->nlink; i++) d->link[i] = strdup(o->link[i]);
    d->pic = NULL;
    d->npic = 0;
    d->tb = malloc(MAX(1, o->ntb) * sizeof(*d->tb));
    if (o->ntb) memcpy(d->tb, o->tb, o->ntb * sizeof(*d->tb));
    memset(d->band, 0, sizeof(d->band));
    d->u = NULL;
    d->nu = d->at = d->saved = 0;
    d->cell = NULL;
    d->ncell = 0;
    d->drag = 0;
    d->stale = true;
    return d;
}

int rd_font(struct rdoc *d, const char *name) {
    for (int i = 0; i < d->nfont; i++)
        if (!strcasecmp(d->font[i], name)) return i;
    if (d->nfont == LEN(d->font)) return rd_family(name);
    snprintf(d->font[d->nfont], sizeof(d->font[0]), "%s", name);
    d->ft[d->nfont] = fnt_of(name);
    return d->nfont++;
}

int rd_face(const struct rdoc *d, const struct cattr *a) {
    return fnt_face(d->ft[a->font < d->nfont ? a->font : 0], a->fl);
}

static void rise(const struct rdoc *d, const struct cattr *a, float size, float *up, float *down) {
    fnt_rise(d->ft[a->font < d->nfont ? a->font : 0], size, up, down);
}

int rd_link(struct rdoc *d, const char *url) {
    if (!url || !*url) return 0;
    for (int i = 0; i < d->nlink; i++)
        if (!strcmp(d->link[i], url)) return i + 1;
    if (d->nlink >= 60000) return 0;
    d->link = realloc(d->link, (d->nlink + 1) * sizeof(*d->link));
    d->link[d->nlink++] = strdup(url);
    return d->nlink;
}

static int pic_add(struct rdoc *d, struct rpic k) {
    if (d->npic >= 60000) return 0;
    d->pic = realloc(d->pic, (d->npic + 1) * sizeof(*d->pic));
    d->pic[d->npic++] = k;
    return d->npic;
}

int rd_pic(struct rdoc *d, const void *data, size_t n, const char *ext, float w, float h) {
    if (!data || !n) return 0;
    if (meta_is(data, n)) {
        size_t m;
        float mw, mh;
        u8 *b = meta_png(data, n, &m, &mw, &mh);
        int k = b ? rd_pic(d, b, m, "png", w > 0 ? w : mw, w > 0 ? h : mh) : 0;
        free(b);
        return k;
    }
    for (int i = 0; i < d->npic; i++)
        if (d->pic[i].n == n && !memcmp(d->pic[i].data, data, n)) {
            struct rpic k = d->pic[i];
            int iw = 1, ih = 1;
            k.src = k.alt = NULL;
            image_size(data, n, &iw, &ih);
            k.w = w > 0 ? w : iw * 0.75f;
            k.h = w > 0 ? h : ih * 0.75f;
            return pic_add(d, k);
        }
    int iw, ih;
    if (!image_size(data, n, &iw, &ih)) return 0;
    struct rpic k = { .data = malloc(n), .n = n, .w = w, .h = h };
    memcpy(k.data, data, n);
    snprintf(k.ext, sizeof(k.ext), "%s", ext);
    if (w <= 0) {
        k.w = iw * 0.75f;
        k.h = ih * 0.75f;
    }
    return pic_add(d, k);
}

static struct rpic *pic_of(const struct rdoc *d, struct cattr a) {
    return a.pic && a.pic <= d->npic ? &d->pic[a.pic - 1] : NULL;
}

void rd_push(struct rdoc *d, struct para *p) {
    d->p = realloc(d->p, (d->np + 1) * sizeof(*d->p));
    d->p[d->np++] = p;
    d->stale = true;
}

struct rtable *rd_table(struct rdoc *d, u32 id) {
    if (id) {
        for (int i = 0; i < d->ntb; i++)
            if (d->tb[i].id == id) return &d->tb[i];
        return NULL;
    }
    u32 k = 1;
    for (int i = 0; i < d->ntb; i++) k = MAX(k, d->tb[i].id + 1);
    d->tb = realloc(d->tb, (d->ntb + 1) * sizeof(*d->tb));
    struct rtable *t = &d->tb[d->ntb++];
    memset(t, 0, sizeof(*t));
    t->id = k;
    t->lines = true;
    t->pad = t->side = PAD;
    return t;
}

static void tables_tidy(struct rdoc *d);

// letters of the fonts Symbol and Wingdings become the signs that they show, so that they need no font of their own
static void signs_tidy(struct rdoc *d, struct para **v, int n) {
    u8 kind[LEN(d->font)] = { 0 };
    int plain = 0;
    for (int i = 0; i < d->nfont; i++) kind[i] = sign_font(d->font[i]);
    while (plain < d->nfont && kind[plain]) plain++;
    if (plain == d->nfont) plain = 0;
    for (int i = 0; i < n; i++) {
        struct para *p = v[i];
        bool some = false;
        for (int r = 0; r < p->nr; r++) some |= kind[p->r[r].a.font < d->nfont ? p->r[r].a.font : 0] != 0;
        for (int k = 0; k + 2 < p->n && !some; k++)
            some = (u8)p->s[k] == 0xEF && ((u8)p->s[k + 1] & 0xFC) == 0x80;  // U+F000 to U+F0FF
        if (!some) continue;
        struct para *q = rp_new(d, p->a.style);
        q->a = p->a;
        struct cattr own = d->st[p->a.style].c;
        int font = own.font < d->nfont && !kind[own.font] ? own.font : plain;
        q->r[0].a = p->r[0].a;
        if (kind[q->r[0].a.font < d->nfont ? q->r[0].a.font : 0]) q->r[0].a.font = font;
        for (int r = 0, at = 0; r < p->nr; at += p->r[r++].n) {
            struct cattr a = p->r[r].a;
            int f = kind[a.font < d->nfont ? a.font : 0];
            for (int k = at; k < at + p->r[r].n;) {
                u32 c;
                int l = utf8_get(p->s + k, &c);
                if (l < 1) break;
                bool own_ = c >= 0xF000 && c < 0xF100;
                u32 s = (own_ || (f && c > 32 && c < 0x100)) && !a.pic ? sign_of(f ? f : 1, c & 255) : 0;
                if (own_ && !s) s = c == 0xF020 ? ' ' : 0x2022;
                char u[8];
                struct cattr b = a;
                if (f) b.font = font;
                rp_add(q, s ? u : p->s + k, s ? utf8_put(u, s) : l, b);
                k += l;
            }
        }
        rp_free(p);
        v[i] = q;
    }
}

void rd_ready(struct rdoc *d) {
    // the empty paragraph of rd_new()
    if (d->np > 1 && !d->p[0]->n && !d->p[0]->a.tbl && d->p[0]->a.rule == 0 && !d->p[0]->a.style &&
        !d->p[0]->a.page_break) {
        rp_free(d->p[0]);
        memmove(d->p, d->p + 1, --d->np * sizeof(*d->p));
    }
    if (!d->np || (d->p[d->np - 1]->a.tbl && !d->only_table)) rd_push(d, rp_new(d, 0));
    tables_tidy(d);
    for (int k = 0; k < 4; k++)
        if (d->band[k].np) {
            struct rband t = { d->p, d->np };
            d->p = d->band[k].p, d->np = d->band[k].np;
            tables_tidy(d);
            d->band[k] = (struct rband){ d->p, d->np };
            d->p = t.p, d->np = t.np;
        }
    signs_tidy(d, d->p, d->np);
    for (int k = 0; k < 4; k++) signs_tidy(d, d->band[k].p, d->band[k].np);
    for (int i = 0; i < d->nu; i++) undo_free(&d->u[i]);
    d->nu = d->at = d->saved = 0;
    d->c = d->a = (struct rpos){ 0, 0 };
    d->typing = false;
    d->stale = true;
    d->rev++;
}

// ---- lines --------------------------------------------------------------------------------------
static float size_of(const struct cattr *a) { return a->size / 2.0f * (a->fl & (C_SUPER | C_SUB) ? 0.64f : 1); }

static bool wide_letter(u32 c) {
    return (c >= 0x2E80 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) ||
        (c >= 0x20000 && c <= 0x3FFFF);
}

static color link_col(const struct rdoc *d) { return d->lcol ? d->lcol : RGB(0x1A5FD0); }

static float list_step(const struct rdoc *d) { return d->step > 0 ? d->step : LIST_STEP; }
static float hang_of(const struct rdoc *d, const struct para *p) {
    return p->a.hang > 0 ? p->a.hang : list_step(d);
}  // from the sign of a list entry to its text
static float first_in(const struct para *p) { return p->a.list ? p->wide : p->a.first; }  // of the first line

color rd_grid(const struct rdoc *d, const struct rtable *t) {
    color ink = d->ink ? d->ink : RGB(0x14171F);
    return t->grid ? t->grid : mix(luma(ink) < 0.5f ? RGB(0xFFFFFF) : RGB(0), ink, 0.3f);
}

static float indent(const struct rdoc *d, const struct para *p) {
    return p->a.left + (p->mw > 0 ? p->mw : p->a.list && p->a.hang <= 0 ? list_step(d) * (p->a.level + 1) : 0);
}

void tab_put(u16 *tab, float at, int how, int lead) {
    int v = CLAMP((int)lroundf(at * 2), 1, 4095), n = 0;
    for (int i = 0; i < RD_TABS; i++)
        if (tab[i] && abs((tab[i] & 4095) - v) > 1) tab[n++] = tab[i];
    memset(tab + n, 0, (RD_TABS - n) * sizeof(*tab));
    if (how < 0 || n == RD_TABS) return;
    for (; n && (tab[n - 1] & 4095) > v; n--) tab[n] = tab[n - 1];
    tab[n] = v | (how & 3) << 12 | (lead & 3) << 14;
}

// where a tab at x leads to: the next place of the paragraph, where its other lines begin, or the next one of all. end:
// of the line
static float next_stop(const struct rdoc *d, const struct para *p, float x, float end, u16 *stop) {
    float hang = p->a.first < 0 && !p->a.list ? p->a.left : 0, step = d->tabs > 1 ? d->tabs : 36;
    *stop = 0;
    for (int i = 0; i < RD_TABS && p->a.tab[i]; i++) {
        float at = TAB_AT(p->a.tab[i]);
        if (at <= x + 0.5f) continue;
        if (hang > x + 0.5f && hang < at) break;
        *stop = p->a.tab[i];
        return TAB_HOW(*stop) ? MIN(at, MAX(end, x)) : at;
    }
    if (hang > x + 0.5f) return hang;
    return (floorf((x + 0.5f) / step) + 1) * step;
}

// a piece of a line with one look: text, a tab, or a picture
struct seg {
    int a, b;
    float x, w;
    struct cattr at;
    u8 lead;
};

static float pic_width(const struct rdoc *d, struct cattr a, float room, float *h) {
    struct rpic *k = pic_of(d, a);
    if (!k) {
        *h = 10;
        return 10;
    }
    float w = k->w, q = k->h;
    if (w > room && room > 8) {
        q *= room / w;
        w = room;
    }
    *h = q;
    return w;
}

// how much of the text behind the tab i stands left of the place where it stops
static float behind(const struct rdoc *d, const struct para *p, const struct seg *o, int i, int k, int how) {
    int e = i + 1, sign = -1;
    float w = 0;
    for (; e < k && p->s[o[e].a] != '\t' && p->s[o[e].a] != '\v'; e++) w += o[e].w;
    if (e == i + 1) return 0;
    const struct seg *q = &o[e - 1];
    int b = q->b, to = b;
    while (b > q->a && p->s[b - 1] == ' ') b--;
    if (b < q->b && !q->at.pic) w -= q->w - text_wn(rd_face(d, &q->at), size_of(&q->at), p->s + q->a, b - q->a);
    if (how != TS_POINT) return how == TS_CENTER ? w / 2 : w;
    for (int c = o[i + 1].a; c + 1 < to; c++)
        if ((p->s[c] == '.' || p->s[c] == ',') && isdigit((u8)p->s[c + 1])) sign = c;
    if (sign >= 0 && p->s[sign] == ',' && sign + 3 < to && isdigit((u8)p->s[sign + 2]) && isdigit((u8)p->s[sign + 3]) &&
        !(sign + 4 < to && isdigit((u8)p->s[sign + 4])))
        sign = -1;  // 1,250
    if (sign < 0) return w;
    w = 0;
    for (e = i + 1; e < k && o[e].a < sign; e++)
        w += o[e].b <= sign ? o[e].w : text_wn(rd_face(d, &o[e].at), size_of(&o[e].at), p->s + o[e].a, sign - o[e].a);
    return w;
}

static struct seg *segments(const struct rdoc *d, const struct para *p, const struct rline *l, int *n) {
    static struct seg *o;
    static int cap;
    int k = 0, at = 0;
    bool tabs = false;
    float x = l->x, room = p->lw - indent(d, p) - p->a.right;
    for (int r = 0; r < p->nr; r++) {
        int from = MAX(at, l->a), to = MIN(at + p->r[r].n, l->b);
        at += p->r[r].n;
        struct cattr a = p->r[r].a;
        int f = rd_face(d, &a);
        float z = size_of(&a);
        while (from < to) {
            if (k == cap) o = realloc(o, (cap = cap * 2 + 64) * sizeof(*o));
            int e = from;
            float w, h;
            char c = p->s[from];
            if (c == '\t') {
                e++;
                w = 0;
                tabs = true;
            } else if (c == '\v') {
                e++;
                w = 0;
            } else if (a.pic) {
                e = MIN(from + 3, to);
                w = pic_width(d, a, room, &h);
            } else {
                while (e < to && p->s[e] != '\t' && p->s[e] != '\v')
                    if (p->s[e++] == ' ' && l->gap > 0 && e > l->wide) break;
                w = text_wn(f, z, p->s + from, e - from);
                if (l->gap > 0 && e > l->wide && p->s[e - 1] == ' ') w += l->gap;
            }
            o[k++] = (struct seg){ from, e, x, w, a, 0 };
            x += w;
            from = e;
        }
    }
    *n = k;
    if (!tabs) return o;
    x = l->x;
    for (int i = 0; i < k; i++) {
        o[i].x = x;
        if (p->s[o[i].a] == '\t') {
            u16 stop;
            float to = next_stop(d, p, x, p->lw - p->a.right, &stop);
            if (TAB_HOW(stop)) to -= behind(d, p, o, i, k, TAB_HOW(stop));
            o[i].w = MAX(to - x, 0), o[i].lead = TAB_LEAD(stop);
        }
        x += o[i].w;
    }
    return o;
}

static float x_of(const struct rdoc *d, const struct para *p, const struct rline *l, int i) {
    int n;
    struct seg *s = segments(d, p, l, &n);
    float x = l->x;
    for (int k = 0; k < n; k++) {
        if (i <= s[k].a) return s[k].x;
        x = s[k].x + s[k].w;
        if (i < s[k].b)
            return p->s[s[k].a] == '\t' || s[k].at.pic
                ? s[k].x
                : s[k].x + text_wn(rd_face(d, &s[k].at), size_of(&s[k].at), p->s + s[k].a, i - s[k].a);
    }
    return x;
}

// from: where the text begins that may be stretched, -1 = none of it
static void finish_line(const struct rdoc *d, struct para *p, int a, int b, float w, float room, bool last, int from) {
    p->l = realloc(p->l, (p->nl + 1) * sizeof(*p->l));
    struct rline *l = &p->l[p->nl];
    memset(l, 0, sizeof(*l));
    l->a = a;
    l->b = b;
    l->w = w;
    float asc = 0, desc = 0, h;
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        int from = at, to = at + p->r[r].n;
        at = to;
        if (to <= a && !(p->nr == 1) && !(a == b && a == p->n && r == p->nr - 1)) continue;
        if (from >= b && b > a) break;
        struct cattr k = p->r[r].a;
        if (k.pic) {
            pic_width(d, k, room, &h);
            asc = MAX(asc, h);
            desc = MAX(desc, 2);
            continue;
        }
        float z = k.size / 2.0f, up, down;
        rise(d, &k, z, &up, &down);
        if (d->even) { up = z, down = 0.2f * z; }
        asc = MAX(asc, up);
        desc = MAX(desc, down);
    }
    float line_ = p->a.line > 0 ? p->a.line : 1;
    bool pic = false;
    for (int r = 0; r < p->nr; r++) pic |= p->r[r].a.pic != 0;
    if (pic) line_ = MIN(line_, 1.1f);
    l->h = (asc + desc) * line_;
    l->asc = !d->even ? asc + (l->h - asc - desc) / 2 : line_ < 1 ? l->h * 0.8f : MAX(l->h - desc, 1);
    if (p->a.fix > 0 && !pic) l->h = p->a.fix, l->asc = d->even ? MAX(l->h - desc, 1) : l->h * 0.8f;
    else if (p->a.fix < 0 && l->h < -p->a.fix) l->asc += -p->a.fix - l->h, l->h = -p->a.fix;
    float ind = indent(d, p) + (p->nl == 0 ? first_in(p) : 0);
    int e = b;
    while (e > a && p->s[e - 1] == ' ') e--;
    if (p->a.align == A_CENTER) ind += (room - w) / 2;
    else if (p->a.align == A_RIGHT) ind += room - w;
    else if (p->a.align == A_JUSTIFY && !last && from >= 0) {
        int gaps = 0;
        for (int i = l->wide = from; i < e; i++) gaps += p->s[i] == ' ';
        if (gaps && room > w) l->gap = (room - w) / gaps;
    }
    l->x = ind;
    p->nl++;
}

static void lay(const struct rdoc *d, struct para *p, float width) {  // breaks a paragraph into lines
    if (p->lw == width && p->nl) return;
    stale(p);
    p->lw = width;
    int i = 0;
    bool forced = false;
    do {
        float room = MAX(12, width - indent(d, p) - p->a.right - (p->nl == 0 ? first_in(p) : 0)), x = 0, ink = 0,
              bx = 0;
        int start = i, brk = -1, j = i, end = -1, r = 0, at = 0, just = i;
        // the text behind a tab may end at its place or stand around it: x counts what is written, PEN says where that
        // ends
        float hold = 0, from = 0;
        u16 stop = 0;
#define PEN(v) (!TAB_HOW(stop) ? (v) : MAX(v, hold + (TAB_HOW(stop) == TS_CENTER ? ((v) - from) / 2 : 0)))
        forced = false;
        while (r < p->nr - 1 && at + p->r[r].n <= i) at += p->r[r++].n;
        while (j < p->n) {
            while (r < p->nr - 1 && at + p->r[r].n <= j) at += p->r[r++].n;
            struct cattr a = p->r[r].a;
            int f = rd_face(d, &a), re = MIN(at + p->r[r].n, p->n), k = j;
            float z = size_of(&a), w, h;
            u8 c = p->s[j];
            if (c == '\v') {
                end = j + 1;
                forced = true;
                break;
            }
            if (c == '\t') {
                float ind = indent(d, p) + (p->nl == 0 ? first_in(p) : 0), pen = PEN(x);
                u16 next;
                float to = next_stop(d, p, ind + pen, width - p->a.right, &next) - ind;
                if ((TAB_HOW(next) ? pen : to) >
                    room) {  // its place is outside: it goes on in the next line, or ends here when nothing follows
                    int q = j;
                    while (q < p->n && (p->s[q] == '\t' || p->s[q] == ' ')) q++;
                    if (q == p->n || p->s[q] == '\v') to = MAX(pen, room);
                    else if (j > start) {
                        end = j;
                        ink = pen;
                        break;
                    }
                }
                just = TAB_HOW(next) ? -1 : j + 1;
                stop = next;
                hold = to;
                from = x = TAB_HOW(next) ? pen : to;
                ink = PEN(x);
                j++;
                brk = j;
                bx = ink;
                continue;
            }
            if (c == ' ') {
                while (k < re && p->s[k] == ' ') k++;
                x += text_wn(f, z, p->s + j, k - j);
                j = k;
                brk = j;
                bx = ink;
                continue;
            }
            bool may = false;
            if (a.pic) {
                k = MIN(j + 3, re);
                w = pic_width(d, a, room, &h);
                may = true;
            } else {
                while (k < re && p->s[k] != ' ' && p->s[k] != '\t' && p->s[k] != '\v') {
                    u32 u;
                    int l = utf8_get(p->s + k, &u);
                    if (wide_letter(u)) {
                        if (k > j) {
                            may = true;
                            break;
                        }
                        k += MAX(l, 1);
                        may = true;
                        break;
                    }
                    k += MAX(l, 1);
                    if ((u == '-' || u == 0x2013 || u == 0x2014 || u == '/') && k < re && k - j > 1 &&
                        !isdigit((u8)p->s[k])) {
                        may = true;
                        break;
                    }
                }
                w = text_wn(f, z, p->s + j, k - j);
            }
            if (PEN(x + w) > room + 0.01f) {
                if (brk > start) {
                    end = brk;
                    ink = bx;
                    break;
                }
                if (j > start && a.pic) {
                    end = j;
                    break;
                }
                int fit = a.pic ? 3 : text_fit(f, z, p->s + j, k - j, room - x);
                if (fit <= 0) {
                    if (j > start) {
                        end = j;
                        break;
                    }
                    u32 u;
                    fit = MAX(1, utf8_get(p->s + j, &u));
                }
                if (fit < k - j) {
                    ink = x + text_wn(f, z, p->s + j, fit);
                    end = j + fit;
                    break;
                }
            }
            x += w;
            ink = PEN(x);
            j = k;
            if (may) {
                brk = j;
                bx = ink;
            }
        }
#undef PEN
        if (end < 0) end = p->n;
        finish_line(d, p, start, end, ink, room, end >= p->n || forced, just);
        i = end;
    } while (i < p->n || forced);
}

// ---- places on pages ----------------------------------------------------------------------------
static float page_top(const struct rdoc *d, int page) {
    return page * (d->ph + d->gap) + d->mt + (page > d->tpage ? d->thead : 0);
}
int rd_page_of(const struct rdoc *d, float y) { return d->ph > 0 ? MAX(0, (int)floorf(y / (d->ph + d->gap))) : 0; }

// moves y to the next page when h does not fit; true at the top of a page
static bool room_for(const struct rdoc *d, float *y, float h) {
    if (d->ph <= 0) return false;
    int g = rd_page_of(d, *y);
    float top = page_top(d, g), bottom = g * (d->ph + d->gap) + d->ph - d->mb;
    if (*y < top) *y = top;
    if (*y + h > bottom + 0.05f && *y > top + 0.05f) {
        *y = page_top(d, g + 1);
        return true;
    }
    return *y <= top + 0.05f;
}

static void cell_add(struct rdoc *d, struct rcell k) {
    static int cap;
    if (d->ncell % 64 == 0 || !d->cell) {
        cap = d->ncell + 64;
        d->cell = realloc(d->cell, cap * sizeof(*d->cell));
    }
    d->cell[d->ncell++] = k;
}

struct trow {
    int from, to;  // its cells
    float y, end, h;
};
struct tjoin {  // a cell of several rows
    int cell, r0, r1;
};

static int by_end(const void *a, const void *b) {
    const struct tjoin *x = a, *y = b;
    return x->r1 != y->r1 ? x->r1 - y->r1 : y->r0 - x->r0;
}

static bool goes_on(const struct rdoc *d, const struct trow *r, int col) {
    for (int k = r->from; k < r->to; k++)
        if (d->cell[k].col == col) return d->cell[k].vjoin;
    return false;
}

static bool same_edge(const struct rdoc *d, int i, int k) {  // neighbours that have their lines together
    if (k < 0 || k >= d->np) return false;
    const struct pattr *a = &d->p[i]->a, *b = &d->p[k]->a;
    return a->edge == b->edge && a->ecol == b->ecol && a->ewide == b->ewide && a->left == b->left &&
        a->right == b->right && a->tbl == b->tbl && a->row == b->row && a->col == b->col &&
        !(k > i ? b : a)->page_break;
}

static float edge_room(
    const struct rdoc *d, int i, int side) {  // that the line above or below a paragraph needs, with its distance
    const struct pattr *a = &d->p[i]->a;
    return a->edge & side && !same_edge(d, i, side == EDGE_TOP ? i - 1 : i + 1) ? a->ewide / 4.0f + a->eroom : 0;
}

static float cell_gap(const struct rdoc *d, int i, int first) {  // free room above a paragraph of a cell
    const struct pattr *a = &d->p[i]->a;
    float above = i > first
        ? edge_room(d, i - 1, EDGE_BOTTOM) + (d->office ? d->p[i - 1]->a.after : MIN(d->p[i - 1]->a.after, 4))
        : 0;
    return above + edge_room(d, i, EDGE_TOP) + (i > first || !d->only_table ? a->before : 0);
}

static float cell_end(const struct rdoc *d, const struct para *p, int i) {  // free room below its last paragraph
    return edge_room(d, i, EDGE_BOTTOM) + (d->office ? p->a.after : 0);
}

static float cell_fill(struct rdoc *d, const struct rcell *c, float y) {  // puts the text there; where it ends
    for (int m = c->p0; m < c->p1; m++) {
        struct para *p = d->p[m];
        y += cell_gap(d, m, c->p0);
        p->y = y;
        for (int g = 0; g < p->nl; g++) {
            room_for(d, &y, p->l[g].h);
            if (!g) p->y = y;
            p->l[g].y = y;
            y += p->l[g].h;
        }
    }
    return y + (c->p1 > c->p0 ? cell_end(d, d->p[c->p1 - 1], c->p1 - 1) : 0);
}

static void row_end(
    struct rdoc *d, struct trow *v, int r, const struct rcell *c, int r0, bool cut) {  // a cell whose last row this is
    const struct rtable *t = rd_table(d, c->tbl);
    float pad = t ? t->pad : 0, rest = 0;
    int va = d->p[c->p0]->a.va;
    if (!cut) {
        float room = v[r].end - v[r].y;
        for (int k = r; k > r0 && fabsf(v[k].y - v[k - 1].end) < .01f; k--) room += v[k - 1].end - v[k - 1].y;
        if (rd_page_of(d, v[r0].y) == rd_page_of(d, v[r].y)) rest = MAX(0, room - c->r.h);
        rest = va == VC_MIDDLE || (!va && d->only_table && t && !t->top) ? rest / 2 : va == VC_BOTTOM ? rest : 0;
    }
    float e = cell_fill(d, c, v[r0].y + pad + rest) + pad;
    if (cut) v[r].end = MAX(v[r].end, e);
}

static int table_rows(struct rdoc *d, int i, float *y, float width) {
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id);
    struct rtable none = { .id = id, .ncol = 1, .w = { width }, .side = PAD };
    if (!t) t = &none;
    float sum = 0;
    for (int k = 0; k < t->ncol; k++) sum += t->w[k];
    // wider than the text: as far as the page has room, otherwise it gets smaller
    float left = t->at == A_LEFT ? MAX(t->left, 6 - d->ml) : 0,
          most = d->ph > 0 && !d->only_table ? t->at == A_LEFT ? d->pw - d->ml - left - 6 : d->pw - 12 : width;
    float q = sum > most ? width / sum : 1;
    if (q < 1) left = 0;
    else if (t->at) left = t->at == A_CENTER ? (width - sum) / 2 : width - sum;
    left = MAX(left, 6 - d->ml);
    struct trow *v = NULL;
    struct tjoin *jn = NULL;
    int n = 0, nj = 0, heads = 0;
    for (; i < d->np && d->p[i]->a.tbl == id; n++) {  // what each cell needs
        int row = d->p[i]->a.row, e = i;
        if (n % 64 == 0 && !(v = realloc(v, (n + 64) * sizeof(*v)))) abort();
        v[n] = (struct trow){ .from = d->ncell };
        while (e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row) {
            int a = e, col = d->p[e]->a.col, span = MAX(1, d->p[e]->a.span);
            float x = d->ml + (d->only_table ? 0 : left), w = 0;
            for (int k = 0; k < t->ncol; k++)
                if (k < col) x += t->w[k] * q;
                else if (k < col + span) w += t->w[k] * q;
            w = MAX(w, d->only_table ? 24 : 3);
            float h = 2 * t->pad;
            for (; e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row && d->p[e]->a.col == col; e++) {
                struct para *p = d->p[e];
                lay(d, p, MAX(w - 2 * t->side, 6));
                float s = 0;
                for (int k = 0; k < p->nl; k++) s += p->l[k].h;
                p->x = x + t->side;
                p->h = s;
                h += s + cell_gap(d, e, a);
            }
            h += cell_end(d, d->p[e - 1], e - 1);
            const struct pattr *at = &d->p[a]->a;
            cell_add(d,
                (struct rcell){ .p0 = a,
                    .p1 = e,
                    .tbl = id,
                    .row = row,
                    .col = col,
                    .span = span,
                    .r = R(x, 0, w, h),
                    .shade = at->shade,
                    .vjoin = at->vjoin && n });
            v[n].h = MAX(v[n].h, d->only_table && at->before > 0 ? at->before : MAX(t->minh, at->high / 2.0f));
        }
        v[n].to = d->ncell;
        if (heads == n && d->p[i]->a.head) heads++;
        i = e;
    }
    for (int r = 0; r < n; r++) {
        bool all = true;
        for (int k = v[r].from; k < v[r].to; k++) all &= d->cell[k].vjoin;
        for (int k = v[r].from; k < v[r].to; k++) {
            struct rcell *c = &d->cell[k];
            int e = r;
            while (e + 1 < n && goes_on(d, &v[e + 1], c->col)) e++;
            c->more = e > r, c->down = c->vjoin ? 0 : e - r + 1;
            if (c->vjoin ? all : e == r) v[r].h = MAX(v[r].h, c->r.h);
            if (c->vjoin || e == r) continue;
            if (nj % 64 == 0 && !(jn = realloc(jn, (nj + 64) * sizeof(*jn)))) abort();
            jn[nj++] = (struct tjoin){ k, r, e };
        }
    }
    if (nj) qsort(jn, nj, sizeof(*jn), by_end);
    for (int k = 0; k < nj; k++) {  // the last row of a joined cell grows when the others have no room for it
        float s = 0;
        for (int r = jn[k].r0; r <= jn[k].r1; r++) s += v[r].h;
        if (s < d->cell[jn[k].cell].r.h) v[jn[k].r1].h += d->cell[jn[k].cell].r.h - s;
    }
    float top = 0, page = d->ph - d->mt - d->mb;
    for (int r = 0; r < heads; r++) top += v[r].h;
    if (d->ph <= 0 || d->only_table || heads == n || top > page * .4f) heads = 0, top = 0;
    d->tpage = 1 << 30, d->thead = 0;
    for (int r = 0, at = 0; r < n; r++) {
        float need =
            r ? v[r].h : MAX(v[r].h, MIN(top + (n > heads ? v[heads].h : 0), page));  // the header is not alone
        for (int k = v[r].from; k < v[r].to; k++) {
            const struct rcell *c = &d->cell[k];
            float s = v[r].h;
            for (int e = r + 1; e < r + c->down && s < c->r.h - .1f; e++) s += v[e].h;
            if (c->down > 1) need = MAX(need, s);
        }
        for (int e = r;
            e + 1 < n && d->p[d->cell[v[e].from].p0]->a.keep & KP_NEXT && need + v[e + 1].h < page - d->thead; e++)
            need += v[e + 1].h;
        bool cut =
            d->ph > 0 && !d->only_table && need > (page - d->thead) * .5f;  // goes over several pages when it has to
        room_for(d, y, cut ? MIN(v[r].h, page * .2f) : need);
        v[r].y = *y, v[r].end = *y + v[r].h;
        if (cut) {
            float h = v[r].h, bottom;
            v[r].end = *y;
            for (int g = rd_page_of(d, *y);
                h > (bottom = g * (d->ph + d->gap) + d->ph - d->mb) - v[r].end + .05f && g < 100000; g++)
                h -= bottom - v[r].end, v[r].end = page_top(d, g + 1);
            v[r].end += h;
            cut = rd_page_of(d, v[r].end - .1f) > rd_page_of(d, *y);
        }
        if (cut) v[r].end = *y;
        for (int k = v[r].from; k < v[r].to; k++)
            if (!d->cell[k].vjoin && !d->cell[k].more) row_end(d, v, r, &d->cell[k], r, cut);
        for (; at < nj && jn[at].r1 == r; at++) row_end(d, v, r, &d->cell[jn[at].cell], jn[at].r0, cut);
        for (int k = v[r].from; k < v[r].to; k++)
            if (d->cell[k].vjoin) cell_fill(d, &d->cell[k], v[r].y);
        if (cut && rd_page_of(d, v[r].end - .1f) == rd_page_of(d, *y))
            v[r].end = MAX(v[r].end, MIN(*y + v[r].h, rd_page_of(d, *y) * (d->ph + d->gap) + d->ph - d->mb));
        *y = v[r].end;
        if (heads && r + 1 == heads) d->tpage = rd_page_of(d, v[r].y), d->thead = top;
        int g0 = rd_page_of(d, v[r].y), g1 = MAX(g0, rd_page_of(d, v[r].end - .1f));
        for (int k = v[r].from; k < v[r].to; k++) {  // a part for each page
            const struct rcell all = d->cell[k];
            for (int g = g0; g <= g1; g++) {
                float a = g == g0 ? v[r].y : page_top(d, g),
                      b = g == g1 ? v[r].end : g * (d->ph + d->gap) + d->ph - d->mb;
                struct rcell part = all;
                part.r.y = a, part.r.h = MAX(b - a, 0), part.more = all.more && g == g1;
                if (g == g0) d->cell[k] = part;
                else part.vjoin = false, cell_add(d, part);
            }
        }
    }
    if (heads && n)  // the header rows once more
        for (int g = d->tpage + 1, last = rd_page_of(d, *y - .1f); g <= last; g++)
            for (int k = v[0].from; k < v[heads - 1].to; k++) {
                struct rcell c = d->cell[k];
                c.dy = g * (d->ph + d->gap) + d->mt - v[0].y, c.r.y += c.dy;
                cell_add(d, c);
            }
    d->thead = 0;
    free(v), free(jn);
    return i;
}

// ---- what stays together --------------------------------------------------------------------------------------
static float gap_above(const struct rdoc *d, int i) {  // between a paragraph or table and what is above it
    const struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL;
    if (d->office) {
        float up = b && !b->a.tbl ? b->a.after : 0, dn = p->a.tbl ? 0 : p->a.before;
        return d->larger ? MAX(up, dn) : up + dn;
    }
    if (!b) return 0;
    if (p->a.tbl) return b->a.tbl ? 6 : MAX(4, b->a.after - 2);
    bool tight = !d->step && b->a.list && p->a.list;
    float s = (b->a.tbl ? 8 : tight ? MIN(b->a.after, 3) : b->a.after) + (tight ? 0 : p->a.before);
    return b->a.style == S_CODE && p->a.style != S_CODE ? s + 8 : s;
}

static float start_lines(const struct para *p) {  // the lines that begin a paragraph on a page
    int n = p->a.keep & KP_LINES ? p->nl : p->a.keep & KP_LONE ? 1 : p->nl <= 3 ? p->nl : 2;
    float h = 0;
    for (int k = 0; k < n && k < p->nl; k++) h += p->l[k].h;
    return h;
}

static float row_need(struct rdoc *d, int i, float width) {  // height of the first row of a table
    const struct pattr *a = &d->p[i]->a;
    const struct rtable *t = rd_table(d, a->tbl);
    float most = 0, sum = 0;
    if (!t) return 30;
    for (int k = 0; k < t->ncol; k++) sum += t->w[k];
    float q = sum > d->pw - 12 ? width / sum : 1;
    for (int e = i; e < d->np && d->p[e]->a.tbl == a->tbl && d->p[e]->a.row == a->row;) {
        int from = e, col = d->p[e]->a.col, end = MIN(t->ncol, col + MAX(1, d->p[e]->a.span));
        float w = 0, h = 2 * t->pad;
        for (int k = col; k < end; k++) w += t->w[k] * q;
        for (; e < d->np && d->p[e]->a.tbl == a->tbl && d->p[e]->a.row == a->row && d->p[e]->a.col == col; e++) {
            lay(d, d->p[e], MAX(MAX(w, 3) - 2 * t->side, 6));
            for (int k = 0; k < d->p[e]->nl; k++) h += d->p[e]->l[k].h;
            h += cell_gap(d, e, from);
        }
        most = MAX(MAX(most, h), d->p[from]->a.high / 2.0f);
    }
    return MAX(most, t->minh);
}

// the room that the beginning of a paragraph or table needs to stand on a page, with what must follow it there
static float start_need(struct rdoc *d, int i, float w, int depth) {
    struct para *p = d->p[i];
    if (p->a.tbl) return row_need(d, i, w);
    lay(d, p, w);
    bool next = (p->a.keep & KP_NEXT || d->st[p->a.style].outline || p->a.style == S_TITLE) && i + 1 < d->np &&
        !d->p[i + 1]->a.page_break && depth < 12;
    float h = edge_room(d, i, EDGE_TOP);
    if (!next) return h + start_lines(p);
    for (int k = 0; k < p->nl; k++) h += p->l[k].h;
    return h + edge_room(d, i, EDGE_BOTTOM) + gap_above(d, i + 1) + start_need(d, i + 1, w, depth + 1);
}

static int lines_here(
    const struct rdoc *d, const struct para *p, int from, float y, float down) {  // how many go on the page of y
    if (d->ph <= 0) return p->nl - from;
    int g = rd_page_of(d, y), n = 0, all = p->nl - from;
    float end = g * (d->ph + d->gap) + d->ph - d->mb + 0.05f, h = y;
    for (; n < all; n++) {
        h += p->l[from + n].h;
        if (h + (n == all - 1 ? down : 0) > end) break;
    }
    if (n == all) return n;
    bool top = y <= page_top(d, g) + 0.05f;
    if (!(p->a.keep & KP_LONE)) {  // not one alone
        if (all - n == 1 && n > (from ? 1 : 2)) n--;
        if (!from && n == 1 && !top) n = 0;
    }
    return top ? MAX(n, 1) : n;
}

void rd_layout(struct rdoc *d) {
    if (!d->stale) return;
    d->stale = false;
    d->ncell = 0;
    float w = d->pw - d->ml - d->mr, y = d->mt, page = d->ph - d->mt - d->mb;
    rd_number(d);
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i];
        bool fresh = p->a.page_break && i && d->ph > 0;
        float s = gap_above(d, i), h = 0;
        if (fresh) y = page_top(d, rd_page_of(d, y) + 1), s = d->office ? p->a.before : 0;
        if (p->a.tbl) {
            y += fresh ? 0 : s;
            i = table_rows(d, i, &y, w);
            continue;
        }
        lay(d, p, w);
        for (int k = 0; k < p->nl; k++) h += p->l[k].h;
        p->x = d->ml;
        p->h = h;
        float up = edge_room(d, i, EDGE_TOP), down = edge_room(d, i, EDGE_BOTTOM);
        y += s;
        if (!fresh && d->ph > 0) {
            float need = start_need(d, i, w, 0);
            room_for(d, &y, need <= page ? need : up + start_lines(p));
        }
        y += up + (p->a.rule ? 4 : 0);
        p->y = y;
        for (int k = 0; k < p->nl;) {
            int fit = lines_here(d, p, k, y, down);
            for (; fit > 0; fit--) p->l[k].y = y, y += p->l[k++].h;
            if (k < p->nl) y = page_top(d, rd_page_of(d, y) + 1);
        }
        p->y = p->nl ? p->l[0].y : y;
        y += down;
        i++;
    }
    d->height = d->ph > 0 ? 0 : y + d->mb;
    d->npages = d->ph > 0 ? rd_page_of(d, MAX(y - 0.5f, 0)) + 1 : 1;
    if (d->ph > 0) d->height = d->npages * (d->ph + d->gap) - d->gap;
}

// ---- undo: paragraphs at..at+nold are replaced --------------------------------------------------
static struct rtable *tables_copy(const struct rdoc *d) {
    struct rtable *t = malloc(MAX(1, d->ntb) * sizeof(*t));
    if (d->ntb) memcpy(t, d->tb, d->ntb * sizeof(*t));
    return t;
}

static void replace(struct rdoc *d, int at, int nold, struct para **p, int n) {
    if (n > nold) d->p = realloc(d->p, (d->np + n - nold) * sizeof(*d->p));
    memmove(d->p + at + n, d->p + at + nold, (d->np - at - nold) * sizeof(*d->p));
    if (n) memcpy(d->p + at, p, n * sizeof(*p));
    d->np += n - nold;
    d->stale = true;
}

static void put_paras(struct rdoc *d, int at, int nold, struct para **p, int n) {
    struct rundo *u = d->at ? &d->u[d->at - 1] : NULL;
    // inside what this step has changed already
    if (u && d->at == d->nu && d->at != d->saved && u->grp == d->grp && at >= u->at && at + nold <= u->at + u->nnew) {
        for (int i = 0; i < nold; i++) rp_free(d->p[at + i]);
        u->nnew += n - nold;
        replace(d, at, nold, p, n);
        d->rev++;
        return;
    }
    while (d->nu > d->at) undo_free(&d->u[--d->nu]);
    if (d->saved > d->nu) d->saved = -1;
    if (d->nu >= 3000) {
        for (int i = 0; i < 500; i++) undo_free(&d->u[i]);
        memmove(d->u, d->u + 500, (d->nu -= 500) * sizeof(*d->u));
        d->saved = d->saved >= 500 ? d->saved - 500 : -1;
    }
    if (d->nu % 64 == 0) d->u = realloc(d->u, (d->nu + 64) * sizeof(*d->u));
    u = &d->u[d->nu++];
    d->at = d->nu;
    *u = (struct rundo){ at, nold, n, malloc(MAX(1, nold) * sizeof(*u->old)), d->c, d->a, d->grp, tables_copy(d),
        d->ntb };
    if (nold) memcpy(u->old, d->p + at, nold * sizeof(*u->old));
    replace(d, at, nold, p, n);
    d->rev++;
}

void rd_group(struct rdoc *d) {
    d->grp++;
    d->kind = K_OTHER;
}

static void step(struct rdoc *d, int kind) {
    double t = now_s();
    if (kind == K_OTHER || kind != d->kind || t - d->last > 1.2) d->grp++;
    d->kind = kind;
    d->last = t;
}

static void flip(struct rdoc *d, struct rundo *u) {
    struct para **now = malloc(MAX(1, u->nnew) * sizeof(*now));
    if (u->nnew) memcpy(now, d->p + u->at, u->nnew * sizeof(*now));
    replace(d, u->at, u->nnew, u->old, u->nold);
    free(u->old);
    u->old = now;
    int n = u->nold;
    u->nold = u->nnew;
    u->nnew = n;
    struct rtable *t = d->tb;
    int nt = d->ntb;
    d->tb = u->tb;
    d->ntb = u->ntb;
    u->tb = t;
    u->ntb = nt;
    struct rpos c = d->c, a = d->a;
    d->c = u->c;
    d->a = u->a;
    u->c = c;
    u->a = a;
}

void rd_undo(struct rdoc *d, bool redo) {
    if (redo ? d->at >= d->nu : !d->at) return;
    u32 g = d->u[redo ? d->at : d->at - 1].grp;
    while (redo ? d->at < d->nu && d->u[d->at].grp == g : d->at && d->u[d->at - 1].grp == g)
        flip(d, &d->u[redo ? d->at++ : --d->at]);
    d->grp++;
    d->kind = K_OTHER;
    d->typing = false;
    d->rev++;
    d->reveal = true;
    d->c.p = CLAMP(d->c.p, 0, d->np - 1);
    d->c.i = CLAMP(d->c.i, 0, d->p[d->c.p]->n);
    d->a.p = CLAMP(d->a.p, 0, d->np - 1);
    d->a.i = CLAMP(d->a.i, 0, d->p[d->a.p]->n);
}

bool rd_dirty(const struct rdoc *d) { return d->at != d->saved; }

// ---- positions ----------------------------------------------------------------------------------
static int cmp(struct rpos a, struct rpos b) { return a.p != b.p ? a.p - b.p : a.i - b.i; }

static void range(const struct rdoc *d, struct rpos *f, struct rpos *t) {
    *f = d->a;
    *t = d->c;
    if (cmp(*f, *t) > 0) {
        *f = d->c;
        *t = d->a;
    }
}

bool rd_some(const struct rdoc *d) { return cmp(d->a, d->c) != 0; }

void rd_select(struct rdoc *d, struct rpos a, struct rpos c) {
    d->a = a;
    d->c = c;
    d->typing = false;
    d->kind = K_OTHER;
    d->reveal = true;
    d->want = -1;
}

static void go(struct rdoc *d, struct rpos q, bool keep_) {
    d->c = q;
    if (!keep_) d->a = q;
    d->typing = false;
    d->kind = K_OTHER;
    d->reveal = true;
}

static struct rpos next_pos(const struct rdoc *d, struct rpos q) {
    struct para *p = d->p[q.p];
    if (q.i < p->n) {
        u32 c;
        q.i += MAX(1, utf8_get(p->s + q.i, &c));
    } else {
        int k = q.p + 1;
        while (k < d->np && hidden(d->p[k])) k++;
        if (k < d->np) q = (struct rpos){ k, 0 };
    }
    return q;
}

static struct rpos prev_pos(const struct rdoc *d, struct rpos q) {
    if (q.i > 0) q.i = utf8_prev(d->p[q.p]->s, q.i);
    else {
        int k = q.p - 1;
        while (k > 0 && hidden(d->p[k])) k--;
        if (k >= 0) q = (struct rpos){ k, d->p[k]->n };
    }
    return q;
}

static int class_of(const struct para *p, int i) {
    u32 c;
    utf8_get(p->s + i, &c);
    return c == ' ' || c == '\t' || c == '\v' || c == 0xA0 ? 0 : c < 128 && !isalnum(c) && c != '_' ? 2 : 1;
}

static struct rpos word_pos(const struct rdoc *d, struct rpos q, int dir) {
    struct para *p = d->p[q.p];
    if (dir > 0) {
        if (q.i >= p->n) return next_pos(d, q);
        int k = class_of(p, q.i);
        while (q.i < p->n && class_of(p, q.i) == k) q = next_pos(d, q);
        while (q.i < p->n && class_of(p, q.i) == 0) q = next_pos(d, q);
        return q;
    }
    if (!q.i) return prev_pos(d, q);
    struct rpos b = prev_pos(d, q);
    while (b.i && class_of(p, b.i) == 0) b = prev_pos(d, b);
    int k = class_of(p, b.i);
    while (b.i) {
        struct rpos e = prev_pos(d, b);
        if (class_of(p, e.i) != k) break;
        b = e;
    }
    return b;
}

static int line_of(const struct para *p, int i, bool end) {
    for (int k = 0; k < p->nl; k++)
        if (i < p->l[k].b || k == p->nl - 1 || (end && i == p->l[k].b)) return k;
    return 0;
}

struct rect rd_caret(struct rdoc *d) {
    rd_layout(d);
    struct para *p = d->p[d->c.p];
    if (!p->nl) return R(d->ml, d->mt, 1, 12);
    struct rline *l = &p->l[line_of(p, d->c.i, false)];
    struct cattr a = rd_at(d, d->c);
    if (d->typing) a = d->type;
    float x = p->x + x_of(d, p, l, d->c.i), z = a.size / 2.0f;
    float as, h;
    rise(d, &a, z, &as, &h);
    h += as;
    if (a.pic) {
        as = l->asc;
        h = l->h;
    }
    return R(x, l->y + l->asc - as, 1, h);
}

static int hit_line(const struct rdoc *d, const struct para *p, const struct rline *l, float x) {
    int n;
    struct seg *s = segments(d, p, l, &n);
    if (!n || x <= s[0].x) return l->a;
    for (int k = 0; k < n; k++)
        if (x < s[k].x + s[k].w) {
            if (s[k].at.pic || p->s[s[k].a] == '\t' || p->s[s[k].a] == '\v')
                return x < s[k].x + s[k].w / 2 ? s[k].a : p->s[s[k].a] == '\v' ? s[k].a : s[k].b;
            char b[1024];
            int m = MIN(s[k].b - s[k].a, 1023);
            memcpy(b, p->s + s[k].a, m);
            b[m] = 0;
            int at = s[k].a + text_at(rd_face(d, &s[k].at), size_of(&s[k].at), b, x - s[k].x);
            return MIN(at, p->n);
        }
    int e = l->b;
    if (e > l->a && p->s[e - 1] == '\v') e--;
    else if (e > l->a && e < p->n) {
        while (e > l->a && p->s[e - 1] == ' ') {
            e--;
            break;
        }
    }
    return e;
}

struct rpos rd_hit(struct rdoc *d, float x, float y) {
    rd_layout(d);
    int from = 0, to = d->np, on = -1;
    for (int k = 0; k < d->ncell; k++)
        if (y >= d->cell[k].r.y && y < d->cell[k].r.y + d->cell[k].r.h) {
            float dx = x < d->cell[k].r.x             ? d->cell[k].r.x - x
                : x > d->cell[k].r.x + d->cell[k].r.w ? x - d->cell[k].r.x - d->cell[k].r.w
                                                      : 0;
            static float best;
            if (from == 0 && to == d->np) best = 1e9f;
            if (dx < best) {
                best = dx;
                from = d->cell[k].p0;
                to = d->cell[k].p1;
                on = k;
            }
        }
    if (on >= 0) y -= d->cell[on].dy;
    while (to < d->np + 1 && from > 0 && on >= 0 && hidden(d->p[from])) {  // the cell that it belongs to
        const struct pattr *a = &d->p[from]->a;
        int k = from - 1;
        while (k >= 0 && d->p[k]->a.tbl == a->tbl && (d->p[k]->a.row == a->row || d->p[k]->a.col != a->col)) k--;
        if (k < 0 || d->p[k]->a.tbl != a->tbl) break;
        to = k + 1;
        while (k > 0 && same_cell(d->p[k - 1], d->p[k])) k--;
        from = k;
    }
    struct rpos q = { from, 0 };
    float best = 1e9f;
    bool cell = to != d->np || from;
    for (int i = from; i < to; i++) {
        struct para *p = d->p[i];
        if (!cell && p->a.tbl) continue;
        for (int k = 0; k < p->nl; k++) {
            struct rline *l = &p->l[k];
            float v = y < l->y ? l->y - y : y > l->y + l->h ? y - l->y - l->h : 0;
            if (v < best) {
                best = v;
                q = (struct rpos){ i, -k - 1 };
                if (v == 0) {
                    i = to;
                    break;
                }
            }
        }
    }
    if (q.i < 0) {
        struct para *p = d->p[q.p];
        q.i = hit_line(d, p, &p->l[-q.i - 1], x - p->x);
    }
    return q;
}

static void vertical(struct rdoc *d, int dir, float dist, bool keep_) {
    struct rect k = rd_caret(d);
    if (d->want < 0) d->want = k.x;
    float w = d->want;
    struct para *p = d->p[d->c.p];
    int l = line_of(p, d->c.i, false);
    struct rpos q = d->c;
    if (dist > 0) q = rd_hit(d, w, k.y + k.h / 2 + dir * dist);
    else if (l + dir >= 0 && l + dir < p->nl) q.i = hit_line(d, p, &p->l[l + dir], w - p->x);
    else {  // the line above or below, of the next paragraph or table cell
        float y = dir < 0 ? p->l[0].y : p->l[p->nl - 1].y + p->l[p->nl - 1].h;
        bool in = p->a.tbl, found = false;
        int i = d->c.p + dir;
        if (i >= 0 && i < d->np && !in && !d->p[i]->a.tbl) {
            struct para *o = d->p[i];
            q = (struct rpos){ i, hit_line(d, o, &o->l[dir < 0 ? o->nl - 1 : 0], w - o->x) };
            found = true;
        }
        if (!found) {
            float best = 1e9f;
            for (int m = 0; m < d->np; m++) {
                struct para *o = d->p[m];
                if (!o->nl || m == d->c.p || hidden(o)) continue;
                struct rline *e = &o->l[dir < 0 ? o->nl - 1 : 0];
                float v = dir < 0 ? y - (e->y + e->h) : e->y - y;
                if (v < -0.5f) continue;
                float cx = 0;
                if (o->a.tbl) {
                    float x0 = o->x - PAD, x1 = o->x + o->lw + PAD;
                    cx = w < x0 ? x0 - w : w > x1 ? w - x1 : 0;
                }
                v += cx * 0.01f;
                if (v < best) {
                    best = v;
                    q = (struct rpos){ m, hit_line(d, o, e, w - o->x) };
                    found = true;
                }
            }
        }
        if (!found) q = dir < 0 ? (struct rpos){ 0, 0 } : (struct rpos){ d->np - 1, d->p[d->np - 1]->n };
    }
    go(d, q, keep_);
    d->want = w;
}

// ---- editing ------------------------------------------------------------------------------------
struct cattr rd_at(const struct rdoc *d, struct rpos q) {
    struct para *p = d->p[q.p];
    struct cattr a = run_at(p, q.i ? q.i - 1 : 0);
    if (q.i && a.link && (q.i >= p->n || run_at(p, q.i).link != a.link)) {
        a.link = 0;
        if (a.col == link_col(d)) a.col = 0;
        a.fl &= ~C_UNDER;
    }
    return a;
}

struct cattr rd_look(const struct rdoc *d) {
    if (d->typing) return d->type;
    if (!rd_some(d)) return rd_at(d, d->c);
    struct rpos f, t;
    range(d, &f, &t);
    if (f.i >= d->p[f.p]->n && f.p < t.p) f = (struct rpos){ f.p + 1, 0 };
    return run_at(d->p[f.p], f.i);
}

static struct cattr type_look(const struct rdoc *d) {
    struct cattr a = d->typing ? d->type : rd_at(d, d->c);
    a.pic = 0;
    return a;
}

void rd_delete(struct rdoc *d) {
    if (!rd_some(d)) return;
    struct rpos f, t;
    range(d, &f, &t);
    struct para *a = d->p[f.p], *b = d->p[t.p];
    struct cattr look = run_at(a, f.i);
    look.pic = 0;
    if (f.p == t.p) {
        struct para *p = rp_copy(a);
        cut_text(p, f.i, t.i);
        if (!p->n) p->r[0].a = look;
        put_paras(d, f.p, 1, &p, 1);
    } else if (same_cell(a, b)) {
        struct para *p = rp_copy(a);
        cut_text(p, f.i, p->n);
        append(p, b, t.i);
        if (!f.i && !a->n) p->a = b->a;
        if (!p->n) p->r[0].a = look;
        put_paras(d, f.p, t.p - f.p + 1, &p, 1);
    } else {  // across the edge of a table: whole tables go, of other cells only the text
        struct para **n = malloc((t.p - f.p + 1) * sizeof(*n));
        int k = 0;
        for (int i = f.p; i <= t.p; i++) {
            struct para *p = d->p[i];
            u32 id = p->a.tbl;
            bool all = i > f.p && i < t.p;
            if (id && all) {
                int x = i, y = i;
                while (x > 0 && d->p[x - 1]->a.tbl == id) x--;
                while (y + 1 < d->np && d->p[y + 1]->a.tbl == id) y++;
                if (x <= f.p || y >= t.p) all = false;
            }
            if (all) continue;
            p = rp_copy(p);
            if (i == t.p) cut_text(p, 0, t.i);
            else if (i == f.p) cut_text(p, f.i, p->n);
            else cut_text(p, 0, p->n);
            n[k++] = p;
        }
        put_paras(d, f.p, t.p - f.p + 1, n, k);
        free(n);
    }
    d->c = d->a = f;
    d->type = look;
    d->typing = true;
    d->reveal = true;
    d->want = -1;
}

void rd_insert(struct rdoc *d, const char *s, int n) {
    if (n < 0) n = strlen(s);
    struct cattr a = type_look(d);
    if (rd_some(d)) { rd_delete(d); }
    struct para *o = d->p[d->c.p], *p = rp_copy(o);
    int k = 0;
    struct para **v = NULL;
    int i = 0, at = d->c.i;
    struct para *tail = NULL;
    if (memchr(s, '\n', n)) {
        tail = rp_copy(o);
        cut_text(tail, 0, at);
        cut_text(p, at, p->n);
    }
    for (;;) {
        const char *e = memchr(s + i, '\n', n - i);
        int m = (e ? e - s : n) - i, z = m;
        if (z && s[i + z - 1] == '\r') z--;
        put_text(p, at, s + i, z, a);
        at += z;
        v = realloc(v, (k + 1) * sizeof(*v));
        v[k++] = p;
        if (!e) break;
        i += m + 1;
        p = rp_new(d, o->a.style);
        p->a = o->a;
        p->a.page_break = 0;
        p->a.rule = 0;
        p->r[0].a = a;
        at = 0;
    }
    if (tail) {
        append(p, tail, 0);
        rp_free(tail);
    }
    int c = d->c.p;
    put_paras(d, c, 1, v, k);
    free(v);
    d->c = d->a = (struct rpos){ c + k - 1, at };
    d->type = a;
    d->typing = true;
    d->reveal = true;
    d->want = -1;
}

static void enter(struct rdoc *d, bool shift) {
    step(d, K_OTHER);
    if (shift) {
        rd_insert(d, "\v", 1);
        return;
    }
    if (rd_some(d)) rd_delete(d);
    // an empty list entry ends the list
    struct para *o = d->p[d->c.p];
    if (o->a.list && !o->n) {
        struct para *p = rp_copy(o);
        if (p->a.level) p->a.level--;
        else p->a.list = 0;
        put_paras(d, d->c.p, 1, &p, 1);
        return;
    }
    if (!d->c.i && o->n && !o->a.tbl) {
        struct para *v[2] = { rp_new(d, o->a.style), rp_copy(o) };
        v[0]->a = o->a;
        v[1]->a.page_break = 0;
        v[1]->a.start = 0;
        v[0]->r[0].a = run_at(o, 0);
        int c = d->c.p;
        put_paras(d, c, 1, v, 2);
        d->c = d->a = (struct rpos){ c + 1, 0 };
        d->reveal = true;
        return;
    }
    bool end = d->c.i == o->n;
    struct cattr a = type_look(d);
    struct para *v[2] = { rp_copy(o), rp_copy(o) };
    cut_text(v[0], d->c.i, o->n);
    cut_text(v[1], 0, d->c.i);
    v[1]->a.page_break = 0;
    v[1]->a.start = 0;
    v[1]->a.checked = 0;
    v[1]->a.rule = 0;
    int nx = d->st[o->a.style].next;
    if (end && nx != o->a.style) {
        struct pattr k = o->a;
        v[1]->a = d->st[nx].p;
        v[1]->a.style = nx;
        rp_cell(v[1], &k);
        a = d->st[nx].c;
    }
    if (!v[1]->n) v[1]->r[0].a = a;
    int c = d->c.p;
    put_paras(d, c, 1, v, 2);
    d->c = d->a = (struct rpos){ c + 1, 0 };
    d->type = a;
    d->typing = end;
    d->reveal = true;
    d->want = -1;
}

static void erase(struct rdoc *d, int dir, bool word) {
    if (rd_some(d)) {
        step(d, K_OTHER);
        rd_delete(d);
        return;
    }
    step(d, K_ERASE);
    struct para *p = d->p[d->c.p];
    if (dir < 0 && !d->c.i) {
        if (p->a.list || p->a.left > 0 || p->a.first > 0) {
            struct para *q = rp_copy(p);
            if (q->a.list) q->a.list = q->a.level = q->a.mark = q->a.lst = q->a.start = 0;
            else q->a.left = q->a.first = 0;
            put_paras(d, d->c.p, 1, &q, 1);
            return;
        }
        if (p->a.page_break) {
            struct para *q = rp_copy(p);
            q->a.page_break = 0;
            put_paras(d, d->c.p, 1, &q, 1);
            return;
        }
        if (!d->c.p) return;
        struct para *b = d->p[d->c.p - 1];
        if (!same_cell(b, p)) {
            if (b->a.tbl && !p->a.tbl && !p->n && d->c.p + 1 < d->np && !d->p[d->c.p + 1]->a.tbl) {
                int c = d->c.p;
                put_paras(d, c, 1, NULL, 0);
                d->c = d->a = (struct rpos){ c - 1, b->n };
                d->reveal = true;
            }
            return;
        }
        if (b->a.rule) {
            int c = d->c.p;
            put_paras(d, c - 1, 1, NULL, 0);
            d->c = d->a = (struct rpos){ c - 1, 0 };
            return;
        }
    }
    if (dir > 0 && d->c.i == p->n) {
        if (d->c.p + 1 >= d->np || !same_cell(p, d->p[d->c.p + 1])) return;
    }
    d->a = word ? word_pos(d, d->c, dir) : dir < 0 ? prev_pos(d, d->c) : next_pos(d, d->c);
    if (word && d->a.p != d->c.p) d->a = dir < 0 ? prev_pos(d, d->c) : next_pos(d, d->c);
    if (rd_some(d)) rd_delete(d);
}

// changes the paragraphs of the selection
static void each_para(struct rdoc *d, void (*fn)(struct rdoc *, struct para *, int from, int to, void *), void *x) {
    struct rpos f, t;
    range(d, &f, &t);
    int n = t.p - f.p + 1;
    struct para **v = malloc(n * sizeof(*v));
    for (int i = 0; i < n; i++) {
        struct para *p = v[i] = rp_copy(d->p[f.p + i]);
        fn(d, p, i ? 0 : f.i, i == n - 1 ? t.i : p->n, x);
    }
    put_paras(d, f.p, n, v, n);
    free(v);
}

struct chars {
    int what;
    struct cattr v;
};

static struct cattr look_with(const struct rdoc *d, struct cattr a, const struct chars *k, int style_) {
    if (k->what & RC_CLEAR) {
        u16 l = a.link, q = a.pic;
        a = d->st[style_].c;
        a.link = l;
        a.pic = q;
    }
    int bits = k->what & 63;
    if (bits & k->v.fl & C_SUPER) a.fl &= ~C_SUB;
    if (bits & k->v.fl & C_SUB) a.fl &= ~C_SUPER;
    a.fl = (a.fl & ~bits) | (k->v.fl & bits);
    if (k->what & RC_FONT) a.font = k->v.font;
    if (k->what & RC_SIZE) a.size = CLAMP(k->v.size, 8, 800);
    if (k->what & RC_COLOR) a.col = k->v.col;
    if (k->what & RC_HI) a.hi = k->v.hi;
    if (k->what & RC_LINK) {
        a.link = k->v.link;
        if (a.link) {
            a.col = link_col(d);
            a.fl |= C_UNDER;
        } else {
            if (a.col == link_col(d)) a.col = 0;
            a.fl &= ~C_UNDER;
        }
    }
    return a;
}

static void chars_in(struct rdoc *d, struct para *p, int from, int to, void *x) {
    if (!p->n) {
        p->r[0].a = look_with(d, p->r[0].a, x, p->a.style);
        return;
    }
    struct crun *r = malloc((p->nr + 2) * 2 * sizeof(*r));
    int k = 0, at = 0;
    for (int i = 0; i < p->nr; i++) {
        int a = at, b = at + p->r[i].n;
        at = b;
        int f = CLAMP(from, a, b), t = CLAMP(to, a, b);
        if (f > a) r[k++] = (struct crun){ f - a, p->r[i].a };
        if (t > f) r[k++] = (struct crun){ t - f, look_with(d, p->r[i].a, x, p->a.style) };
        if (b > MAX(t, f)) r[k++] = (struct crun){ b - MAX(t, f), p->r[i].a };
    }
    free(p->r);
    p->r = r;
    p->nr = k;
    tidy(p);
    stale(p);
}

void rd_chars(struct rdoc *d, int what, struct cattr v) {
    struct chars k = { what, v };
    if (!rd_some(d)) {
        d->type = look_with(d, type_look(d), &k, d->p[d->c.p]->a.style);
        d->typing = true;
        if (!d->p[d->c.p]->n) {
            rd_group(d);
            struct para *p = rp_copy(d->p[d->c.p]);
            p->r[0].a = d->type;
            put_paras(d, d->c.p, 1, &p, 1);
        }
        return;
    }
    rd_group(d);
    each_para(d, chars_in, &k);
    d->typing = false;
}

struct paras {
    int what;
    struct pattr v;
};

static void paras_in(struct rdoc *d, struct para *p, int from, int to, void *x) {
    struct paras *k = x;
    (void)from;
    (void)to;
    if (k->what & RP_STYLE) {
        const struct rstyle *o = &d->st[p->a.style], *n = &d->st[k->v.style];
        for (int i = 0; i < p->nr; i++) {
            struct cattr *a = &p->r[i].a;
            if (a->col == o->c.col) a->col = n->c.col;
            if (a->size == o->c.size) a->size = n->c.size;
            if (a->font == o->c.font) a->font = n->c.font;
            if ((a->fl & 3) == (o->c.fl & 3)) a->fl = (a->fl & ~3) | (n->c.fl & 3);
        }
        struct pattr was = p->a;
        int al = was.align == o->p.align ? n->p.align : was.align;
        p->a = n->p;
        p->a.style = k->v.style;
        p->a.align = al;
        rp_cell(p, &was);
        p->a.page_break = was.page_break;
        tidy(p);
    }
    if (k->what & RP_ALIGN) p->a.align = k->v.align;
    if (k->what & RP_LIST) {
        p->a.list = k->v.list;
        p->a.mark = p->a.list ? k->v.mark : 0;
        p->a.lst = p->a.list == LS_NUMBER ? k->v.lst : 0;
        p->a.start = 0;
        if (p->a.hang > 0) p->a.left = 0, p->a.hang = 0;
        if (!p->a.list) p->a.level = 0;
    }
    if (k->what & RP_LINE) p->a.line = k->v.line, p->a.fix = 0;
    if (k->what & RP_FIX) p->a.fix = k->v.fix;
    if (k->what & RP_KEEP) p->a.keep = k->v.keep;
    if (k->what & RP_EDGE)
        p->a.edge = k->v.edge, p->a.ecol = k->v.ecol, p->a.ewide = k->v.ewide, p->a.eroom = k->v.eroom;
    if (k->what & RP_RIGHT) p->a.right = k->v.right;
    if (k->what & RP_LEFT) p->a.left = k->v.left;
    if (k->what & RP_BEFORE) p->a.before = MAX(0, k->v.before);
    if (k->what & RP_AFTER) p->a.after = MAX(0, k->v.after);
    if (k->what & RP_BREAK) p->a.page_break = k->v.page_break;
    if (k->what & RP_SHADE) p->a.shade = k->v.shade;
    if (k->what & RP_CHECK) p->a.checked = k->v.checked;
    if (k->what & RP_FIRST) p->a.first = k->v.first;
    if (k->what & RP_TABS) memcpy(p->a.tab, k->v.tab, sizeof(p->a.tab));
    if (k->what & RP_INDENT) {
        if (p->a.list) {
            int was = p->a.level;
            p->a.level = CLAMP(was + (k->v.left > 0 ? 1 : -1), 0, 8);
            if (p->a.hang > 0) p->a.left = MAX(p->a.hang, p->a.left + (p->a.level - was) * p->a.hang);
            if (d->lsize[was] && d->lsize[p->a.level])
                for (int i = 0; i < p->nr; i++)
                    if (p->r[i].a.size == d->lsize[was]) p->r[i].a.size = d->lsize[p->a.level];
            tidy(p);
        } else p->a.left = clampf(p->a.left + k->v.left, 0, 300);
    }
    stale(p);
}

void rd_paras(struct rdoc *d, int what, struct pattr v) {
    struct paras k = { what, v };
    if (what & RP_LIST && v.list == LS_NUMBER && !v.lst && !v.mark) {  // goes on with the list next to it
        struct rpos f, t;
        range(d, &f, &t);
        for (int i = 0; i < 2; i++) {
            int n = i ? t.p + 1 : f.p - 1;
            const struct para *q = n >= 0 && n < d->np ? d->p[n] : NULL;
            if (!q || q->a.list != LS_NUMBER || !same_cell(q, d->p[f.p]) || q->mw > 0) continue;
            k.v.lst = q->a.lst;
            k.v.mark = q->a.level == d->p[f.p]->a.level ? q->a.mark : 0;
            break;
        }
    }
    rd_group(d);
    bool t = d->typing;
    each_para(d, paras_in, &k);
    if (what & RP_STYLE) {
        d->typing = false;
    } else d->typing = t;
}

void rd_style_from_here(struct rdoc *d) {
    struct para *h = d->p[d->c.p];
    int s = h->a.style;
    struct rstyle old = d->st[s], *n = &d->st[s];
    n->c = rd_look(d);
    n->c.link = n->c.pic = 0;
    n->c.hi = 0;
    struct pattr k = h->a;
    n->p = (struct pattr){ .align = k.align,
        .left = k.list ? old.p.left : k.left,
        .first = k.first,
        .right = k.right,
        .before = k.before,
        .after = k.after,
        .line = k.line,
        .fix = k.fix,
        .keep = k.keep,
        .edge = k.edge,
        .ewide = k.ewide,
        .eroom = k.eroom,
        .ecol = k.ecol,
        .shade = k.tbl ? old.p.shade : k.shade };
    rd_group(d);
    for (int i = 0; i < d->np; i++)
        if (d->p[i]->a.style == s) {
            struct para *p = rp_copy(d->p[i]);
            for (int r = 0; r < p->nr; r++) {
                struct cattr *a = &p->r[r].a;
                if (a->col == old.c.col) a->col = n->c.col;
                if (a->size == old.c.size) a->size = n->c.size;
                if (a->font == old.c.font) a->font = n->c.font;
                if ((a->fl & 3) == (old.c.fl & 3)) a->fl = (a->fl & ~3) | (n->c.fl & 3);
            }
            struct pattr was = p->a;
            p->a = n->p;
            p->a.style = s;
            p->a.list = was.list;
            p->a.level = was.level;
            p->a.mark = was.mark;
            p->a.lst = was.lst;
            p->a.start = was.start;
            p->a.checked = was.checked;
            p->a.page_break = was.page_break;
            rp_cell(p, &was);
            tidy(p);
            put_paras(d, i, 1, &p, 1);
        }
}

char *rd_text(const struct rdoc *d, bool sel) {
    struct rpos f = { 0, 0 }, t = { d->np - 1, d->p[d->np - 1]->n };
    if (sel) range(d, &f, &t);
    struct str o = { 0 };
    put(&o, "", 0);
    for (int i = f.p; i <= t.p; i++) {
        struct para *p = d->p[i];
        if (i > f.p) {
            struct para *b = d->p[i - 1];
            put(&o, b->a.tbl && b->a.tbl == p->a.tbl && b->a.row == p->a.row && b->a.col != p->a.col ? "\t" : "\n", 1);
        }
        int a = i == f.p ? f.i : 0, b = i == t.p ? t.i : p->n;
        for (int k = a; k < b; k++)
            if (!strncmp(p->s + k, PIC, 3)) k += 2;
            else put(&o, p->s[k] == '\v' ? "\n" : p->s + k, 1);
    }
    if (!o.b) return strdup("");
    return o.b;
}

// ---- cut and paste: other apps get plain text, this one keeps the look --------------------------
static struct rdoc *clip;
static char *clip_plain;

static struct para *adopt(struct rdoc *to, const struct rdoc *from, const struct para *q) {
    struct para *p = rp_copy(q);
    for (int i = 0; i < p->nr; i++) {
        struct cattr *a = &p->r[i].a;
        if (to == from) break;
        a->font = rd_font(to, from->font[a->font < from->nfont ? a->font : 0]);
        if (a->link) a->link = a->link <= from->nlink ? rd_link(to, from->link[a->link - 1]) : 0;
        if (a->pic) {
            struct rpic *k = pic_of(from, *a);
            a->pic = k ? rd_pic(to, k->data, k->n, k->ext, k->w, k->h) : 0;
            if (a->pic && k->alt) to->pic[a->pic - 1].alt = strdup(k->alt);
            if (a->pic && k->src) to->pic[a->pic - 1].src = strdup(k->src);
        }
    }
    if (p->a.style >= to->nst) p->a.style = 0;
    return p;
}

static void copy_sel(struct rdoc *d) {
    if (!rd_some(d)) return;
    struct rpos f, t;
    range(d, &f, &t);
    rd_free(clip);
    clip = rd_new();
    rp_free(clip->p[0]);
    clip->np = 0;
    free(clip->tb);
    clip->tb = tables_copy(d);
    clip->ntb = d->ntb;
    for (int i = f.p; i <= t.p; i++) {
        struct para *p = adopt(clip, d, d->p[i]);
        if (i == t.p) cut_text(p, t.i, p->n);
        if (i == f.p) cut_text(p, 0, f.i);
        rd_push(clip, p);
    }
    u32 one = clip->p[0]->a.tbl;
    bool cell = true;
    for (int i = 0; i < clip->np; i++)
        if (!same_cell(clip->p[0], clip->p[i])) cell = false;
    if (one && cell)
        for (int i = 0; i < clip->np; i++) clip->p[i]->a.tbl = clip->p[i]->a.head = 0;
    tables_tidy(clip);
    free(clip_plain);
    clip_plain = rd_text(d, true);
    clipboard_set(clip_plain, -1);
}

bool (*rd_paste_pic)(const char *path);

static void paste(struct rdoc *d, bool plain) {
    const char *f = plain || !rd_paste_pic ? NULL : clip_picture();
    if (f && rd_paste_pic(f)) return;
    const char *t = clipboard_text();
    if (!*t) return;
    rd_group(d);
    if (plain || !clip || !clip_plain || strcmp(clip_plain, t)) {
        rd_insert(d, t, -1);
        return;
    }
    if (rd_some(d)) rd_delete(d);
    struct para *o = d->p[d->c.p], *head = rp_copy(o), *tail = rp_copy(o);
    cut_text(head, d->c.i, o->n);
    cut_text(tail, 0, d->c.i);
    struct para **v = malloc((clip->np + 2) * sizeof(*v));
    int k = 0;
    u32 was = 0, now = 0;
    bool cell = o->a.tbl;
    for (int i = 0; i < clip->np; i++) {
        struct para *p = adopt(d, clip, clip->p[i]);
        if (cell) {
            rp_cell(p, &o->a);
        } else if (p->a.tbl) {
            if (p->a.tbl != was) {
                was = p->a.tbl;
                struct rtable *q = rd_table(clip, was), c = q ? *q : (struct rtable){ .ncol = 1, .w = { 200 } },
                              *n = rd_table(d, 0);
                c.id = n->id;
                *n = c;
                now = c.id;
            }
            p->a.tbl = now;
        }
        if (!i && !p->a.tbl == !head->a.tbl) {
            if (head->n || clip->np == 1) {
                append(head, p, 0);
                rp_free(p);
                p = head;
            } else {
                p->a.page_break |= head->a.page_break;
                rp_free(head);
            }
            v[k++] = p;
        } else {
            if (!i) {
                if (head->n) v[k++] = head;
                else rp_free(head);
            }
            v[k++] = p;
        }
    }
    struct rpos at = { d->c.p + k - 1, v[k - 1]->n };
    if (!v[k - 1]->a.tbl == !tail->a.tbl) {
        append(v[k - 1], tail, 0);
        rp_free(tail);
    } else {
        v[k++] = tail;
        at = (struct rpos){ d->c.p + k - 1, 0 };
    }
    put_paras(d, d->c.p, 1, v, k);
    free(v);
    d->c = d->a = at;
    d->typing = false;
    d->reveal = true;
}

void rd_clip(struct rdoc *d, int what) {
    if (what < 2) {
        copy_sel(d);
        if (what) {
            rd_group(d);
            rd_delete(d);
        }
    } else paste(d, what == 3);
}

// ---- tables, pictures, rules --------------------------------------------------------------------
// puts a paragraph below the cursor, or in its place when it is empty
static void whole(struct rdoc *d, struct para *p, bool after) {
    struct para *o = d->p[d->c.p];
    if (after && !o->n && !o->a.rule && d->c.p + 1 < d->np) {
        put_paras(d, d->c.p, 1, &p, 1);
        return;
    }
    struct para *v[3];
    int k = 0, c = d->c.p;
    if (o->n || o->a.rule) {
        v[k] = rp_copy(o);
        cut_text(v[k++], d->c.i, o->n);
    }
    v[k++] = p;
    v[k] = rp_copy(o);
    cut_text(v[k], 0, d->c.i);
    v[k]->a.rule = 0;
    v[k++]->a.page_break = 0;
    put_paras(d, c, 1, v, k);
    d->c = d->a = (struct rpos){ c + k - 1, 0 };
}

void rd_insert_rule(struct rdoc *d) {
    rd_group(d);
    if (rd_some(d)) rd_delete(d);
    struct para *p = rp_new(d, 0);
    rp_cell(p, &d->p[d->c.p]->a);
    p->a.rule = 1;
    whole(d, p, true);
    if (d->p[d->c.p]->a.rule && d->c.p + 1 < d->np) go(d, (struct rpos){ d->c.p + 1, 0 }, false);
}

void rd_insert_pic(struct rdoc *d, int pic) {
    if (!pic) return;
    rd_group(d);
    if (rd_some(d)) rd_delete(d);
    struct cattr a = type_look(d);
    struct rpic *k = &d->pic[pic - 1];
    float w = d->pw - d->ml - d->mr;
    if (d->p[d->c.p]->a.tbl) w = 160;
    if (k->w > w) {
        k->h *= w / k->w;
        k->w = w;
    }
    a.pic = pic;
    a.link = 0;
    struct para *p = rp_copy(d->p[d->c.p]);
    put_text(p, d->c.i, PIC, 3, a);
    put_paras(d, d->c.p, 1, &p, 1);
    d->c.i += 3;
    d->a = d->c;
    d->typing = false;
    d->reveal = true;
}

void rd_insert_table(struct rdoc *d, int rows, int cols) {
    if (d->p[d->c.p]->a.tbl) return;
    rows = CLAMP(rows, 1, 200);
    cols = CLAMP(cols, 1, 20);
    rd_group(d);
    if (rd_some(d)) rd_delete(d);
    if (d->p[d->c.p]->a.tbl) return;
    struct para *o = d->p[d->c.p], *tail = NULL;
    int k = 0, c = d->c.p;
    struct para **v = malloc((rows * cols + 2) * sizeof(*v));
    if (o->n) {
        v[k] = rp_copy(o);
        cut_text(v[k++], d->c.i, o->n);
    }
    tail = rp_copy(o);
    cut_text(tail, 0, d->c.i);
    tail->a.page_break = 0;
    put_paras(d, c, 0, NULL, 0);
    struct rtable *t = rd_table(d, 0);
    t->ncol = cols;
    for (int i = 0; i < cols; i++) t->w[i] = (d->pw - d->ml - d->mr) / cols;
    int first = k;
    for (int r = 0; r < rows; r++)
        for (int i = 0; i < cols; i++) {
            struct para *p = rp_new(d, 0);
            p->a.tbl = t->id;
            p->a.row = r;
            p->a.col = i;
            p->a.after = 0;
            if (!r && rows > 1) {
                p->a.head = 1;
                p->a.shade = RGB(0xEEF1F6);
                p->r[0].a.fl |= C_BOLD;
            }
            v[k++] = p;
        }
    v[k++] = tail;
    put_paras(d, c, 1, v, k);
    free(v);
    d->c = d->a = (struct rpos){ c + first, 0 };
    d->typing = false;
    d->reveal = true;
}

// Tables are changed as a grid: every row has every column, a joined cell covers the slots to its right (span 0 there).
struct slot {
    struct para **p;
    int n, span;
    bool vjoin;
    color shade;
    u16 high;
    u8 va;
};

struct tgrid {
    struct slot *s;
    int rows, cols;
    u32 id;
    u8 brk;  // the table begins on a new page
};

#define SLOT(G, R_, C_) (&(G)->s[(R_) * (G)->cols + (C_)])

static void slot_add(struct slot *s, struct para *p) {
    s->p = realloc(s->p, (s->n + 1) * sizeof(*s->p));
    s->p[s->n++] = p;
}

static struct para *slot_empty(struct rdoc *d, const struct para *like) {
    struct para *q = rp_new(d, 0);
    q->a.after = 0;
    if (like) {
        q->a.head = like->a.head;
        q->a.align = like->a.align;
        q->r[0].a = like->r[0].a;
        q->r[0].a.pic = q->r[0].a.link = 0;
    }
    return q;
}

static void grid_fill(struct rdoc *d, struct tgrid *g) {  // spans end before the next cell, missing cells are added
    for (int r = 0; r < g->rows; r++)
        for (int c = 0; c < g->cols;) {
            struct slot *s = SLOT(g, r, c);
            if (!s->n) {
                slot_add(s,
                    slot_empty(d,
                        c && SLOT(g, r, c - 1)->n                                           ? SLOT(g, r, c - 1)->p[0]
                            : r && SLOT(g, r - 1, c)->n && !SLOT(g, r - 1, c)->p[0]->a.head ? SLOT(g, r - 1, c)->p[0]
                                                                                            : NULL));
                s->span = 1;
            }
            int e = 1, want = CLAMP(s->span, 1, g->cols - c);
            while (e < want && !SLOT(g, r, c + e)->n) e++;
            s->span = e;
            for (int k = 1; k < e; k++) SLOT(g, r, c + k)->span = 0;
            c += e;
        }
}

// copies the paragraphs; rows are counted anew
static struct tgrid grid_read(struct rdoc *d, struct para *const *p, int n, int cols) {
    struct tgrid g = { .cols = CLAMP(cols, 1, 32), .id = n ? p[0]->a.tbl : 0, .brk = n ? p[0]->a.page_break : 0 };
    int last = -1;
    for (int i = 0; i < n; i++) {
        if (p[i]->a.row != last) {
            last = p[i]->a.row;
            g.rows++;
        }
    }
    g.s = calloc((size_t)MAX(1, g.rows) * g.cols, sizeof(*g.s));
    int r = -1;
    last = -1;
    for (int i = 0; i < n; i++) {
        if (p[i]->a.row != last) {
            last = p[i]->a.row;
            r++;
        }
        struct slot *s = SLOT(&g, r, MIN(p[i]->a.col, g.cols - 1));
        if (!s->n) {
            s->span = MAX(1, p[i]->a.span);
            s->vjoin = p[i]->a.vjoin;
            s->shade = p[i]->a.shade;
            s->high = p[i]->a.high, s->va = p[i]->a.va;
        }
        slot_add(s, rp_copy(p[i]));
    }
    grid_fill(d, &g);
    return g;
}

static struct para **grid_write(struct rdoc *d, struct tgrid *g, int *n) {  // frees the grid
    grid_fill(d, g);
    struct para **v = NULL;
    int k = 0;
    for (int r = 0; r < g->rows; r++) {
        u16 high = 0;
        for (int c = 0; c < g->cols; c++) high = MAX(high, SLOT(g, r, c)->high);
        for (int c = 0; c < g->cols; c++) {
            struct slot *s = SLOT(g, r, c);
            if (s->vjoin && (!r || SLOT(g, r - 1, c)->span != s->span)) s->vjoin = false;
            v = realloc(v, (k + s->n + 1) * sizeof(*v));
            for (int i = 0; i < s->n; i++) {
                struct pattr *a = &s->p[i]->a;
                a->tbl = g->id;
                a->row = r;
                a->col = c;
                a->span = s->span;
                a->vjoin = s->vjoin;
                a->shade = s->shade;
                a->high = high, a->va = s->va;
                a->page_break = 0;
                a->head = s->p[0]->a.head;
                stale(s->p[i]);
                v[k++] = s->p[i];
            }
            free(s->p);
            s->p = NULL;
            s->n = 0;
        }
    }
    free(g->s);
    if (k) v[0]->a.page_break = g->brk;
    *n = k;
    return v;
}

static void grid_rows(struct tgrid *g, int at, int n) {  // n > 0: new empty rows, n < 0: rows are removed
    if (n < 0)
        for (int i = at * g->cols; i < (at - n) * g->cols; i++) {
            for (int k = 0; k < g->s[i].n; k++) rp_free(g->s[i].p[k]);
            free(g->s[i].p);
        }
    int rows = g->rows + n;
    struct slot *s = calloc((size_t)MAX(1, rows) * g->cols, sizeof(*s));
    memcpy(s, g->s, at * g->cols * sizeof(*s));
    int from = n < 0 ? at - n : at, to = n < 0 ? at : at + n;
    memcpy(s + to * g->cols, g->s + from * g->cols, (g->rows - from) * g->cols * sizeof(*s));
    free(g->s);
    g->s = s;
    g->rows = rows;
}

static void tables_tidy(struct rdoc *d) {  // after reading a file and for the clipboard, without undo
    struct para **o = NULL;
    int k = 0;
    for (int i = 0; i < d->np;) {
        u32 id = d->p[i]->a.tbl;
        int e = i + 1;
        if (id)
            while (e < d->np && d->p[e]->a.tbl == id) e++;
        if (!id) {
            o = realloc(o, (k + 1) * sizeof(*o));
            o[k++] = d->p[i++];
            continue;
        }
        struct rtable *t = rd_table(d, id);
        if (!t) {
            t = rd_table(d, 0);
            t->id = id;
            t->ncol = 1;
            t->w[0] = 200;
        }
        struct tgrid g = grid_read(d, d->p + i, e - i, t->ncol);
        int n;
        struct para **v = grid_write(d, &g, &n);
        o = realloc(o, (k + n) * sizeof(*o));
        memcpy(o + k, v, n * sizeof(*v));
        k += n;
        free(v);
        for (; i < e; i++) rp_free(d->p[i]);
    }
    free(d->p);
    d->p = o;
    d->np = k;
    d->stale = true;
}

static void wants(
    const struct rdoc *d, const struct para *p, float *least, float *most) {  // the longest word, the longest line
    float in = p->a.list ? indent(d, p) : MAX(p->a.left + MAX(p->a.first, 0), 0), word = 0, line = 0;
    int at = 0;
    for (int r = 0; r < p->nr; at += p->r[r++].n) {
        const struct cattr *a = &p->r[r].a;
        int face = rd_face(d, a), end = at + p->r[r].n;
        float z = size_of(a), h;
        for (int i = at, e; i < end; i = e) {
            char c = p->s[i];
            e = i + 1;
            if (c == '\v') word = line = 0;
            else if (c == ' ' || c == '\t') word = 0, line += c == '\t' ? 4 * z : text_wn(face, z, " ", 1);
            else {
                while (e < end && !strchr(" \t\v", p->s[e])) e++;
                float w = a->pic ? pic_width(d, *a, 1e6f, &h) : text_wn(face, z, p->s + i, e - i);
                word += w, line += w;
            }
            *least = MAX(*least, word + in), *most = MAX(*most, line + in);
        }
    }
}

void rd_fit(struct rdoc *d, u32 id) {
    struct rtable *t = rd_table(d, id);
    if (!t || t->ncol < 1) return;
    float lo[32] = { 0 }, hi[32] = { 0 }, room = d->pw - d->ml - d->mr, a = 0, b = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < d->np; i++) {
            const struct para *p = d->p[i];
            int c = p->a.col, span = CLAMP(p->a.span, 1, t->ncol - c);
            if (p->a.tbl != id || c >= t->ncol || (span > 1) != pass || p->a.vjoin) continue;
            float l = 0, h = 0;
            wants(d, p, &l, &h);
            l += 2 * t->side + 1, h += 2 * t->side + 1;
            for (int k = c; k < c + span; k++) l -= pass ? lo[k] : 0, h -= pass ? hi[k] : 0;
            for (int k = c; k < c + span; k++)
                if (pass) lo[k] += MAX(l, 0) / span, hi[k] += MAX(h, 0) / span;
                else lo[k] = MAX(lo[k], l), hi[k] = MAX(hi[k], h);
        }
    for (int k = 0; k < t->ncol; k++)
        lo[k] = MAX(lo[k], 2 * t->side + 8), hi[k] = MAX(hi[k], lo[k]), a += lo[k], b += hi[k];
    bool done[32] = { 0 };
    for (bool more = b > room && a < room; more;) {  // narrow columns get all they want, the others share the rest
        int left = 0;
        for (int k = 0; k < t->ncol; k++) left += !done[k];
        more = false;
        for (int k = 0; k < t->ncol && left; k++)
            if (!done[k] && hi[k] <= room / left && a - lo[k] <= room - hi[k])
                done[k] = more = true, room -= hi[k], a -= lo[k], b -= hi[k], left--;
    }
    for (int k = 0; k < t->ncol; k++)
        t->w[k] = clampf(b <= room || done[k] ? hi[k]
                : a >= room                   ? lo[k] * room / a
                                              : lo[k] + (hi[k] - lo[k]) * (room - a) / MAX(b - a, .01f),
            3, 1500);
    d->stale = true;
}

void rd_table_do(struct rdoc *d, int what, color shade_) {
    struct para *o = d->p[d->c.p];
    u32 id = o->a.tbl;
    struct rtable *t = id ? rd_table(d, id) : NULL;
    if (!t) return;
    int x = d->c.p, y = d->c.p + 1;
    while (x && d->p[x - 1]->a.tbl == id) x--;
    while (y < d->np && d->p[y]->a.tbl == id) y++;
    struct pattr a = o->a, b = d->p[d->a.p]->a;
    if (b.tbl != id) b = a;
    int row = MIN(a.row, b.row), row2 = MAX(a.row, b.row), col = MIN(a.col, b.col),
        col2 = MAX(a.col + MAX(1, a.span), b.col + MAX(1, b.span)) - 1;
    bool one = a.row == b.row && a.col == b.col;
    if ((what == RT_COL_LEFT || what == RT_COL_RIGHT) && t->ncol >= 20) return;
    if ((what == RT_ROW_ABOVE || what == RT_ROW_BELOW) && y - x > 60000) return;
    // the undo step now holds the old columns, too
    rd_group(d);
    put_paras(d, x, 0, NULL, 0);
    struct tgrid g = grid_read(d, d->p + x, y - x, t->ncol);
    int rows = g.rows, want_r = row, want_c = col, n = 0;
    row2 = MIN(row2, rows - 1);
    col2 = MIN(col2, g.cols - 1);
    struct para **v = NULL;
    if (what == RT_DEL || (what == RT_DEL_ROW && !row && row2 == rows - 1) ||
        (what == RT_DEL_COL && !col && col2 == g.cols - 1)) {
        grid_rows(&g, 0, -rows);
        free(g.s);
        put_paras(d, x, y - x, NULL, 0);
        d->c = d->a = (struct rpos){ MIN(x, d->np - 1), 0 };
        d->typing = false;
        d->reveal = true;
        return;
    }
    if (what == RT_ROW_ABOVE || what == RT_ROW_BELOW) {
        int at = what == RT_ROW_ABOVE ? row : row2 + 1, from = what == RT_ROW_ABOVE ? row + 1 : row2;
        grid_rows(&g, at, 1);
        want_r = at;
        for (int c = 0; c < g.cols; c++) {
            struct slot *q = SLOT(&g, from, c), *s = SLOT(&g, at, c);
            if (!q->n) continue;
            struct para *p = slot_empty(d, q->p[0]);
            s->span = q->span;
            s->shade = q->shade;
            s->high = q->high, s->va = q->va;
            if (what == RT_ROW_BELOW && p->a.head) {
                p->a.head = 0;
                s->shade = 0;
                p->r[0].a.fl &= ~C_BOLD;
            }
            slot_add(s, p);
            s->vjoin = at + 1 < g.rows && SLOT(&g, at + 1, c)->vjoin;
        }
    } else if (what == RT_COL_LEFT || what == RT_COL_RIGHT || what == RT_DEL_COL) {
        int cut = what == RT_DEL_COL ? col2 - col + 1 : 0, at = what == RT_COL_RIGHT ? col2 + 1 : col,
            cols = g.cols + (cut ? -cut : 1);
        struct slot *s = calloc((size_t)rows * cols, sizeof(*s));
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < g.cols; c++) {
                struct slot q = *SLOT(&g, r, c);
                if (!q.n) continue;
                int e = c + q.span, to = c;
                if (cut) {
                    if (c < col) q.span -= MAX(0, MIN(e, col2 + 1) - col);
                    else if (c > col2) to = c - cut;
                    else if (e > col2 + 1) {
                        q.span = e - col2 - 1;
                        to = col;
                    } else {
                        for (int i = 0; i < q.n; i++) rp_free(q.p[i]);
                        free(q.p);
                        continue;
                    }
                } else {
                    if (c >= at) to = c + 1;
                    else if (e > at) q.span++;
                    if (what == RT_COL_LEFT ? c == at : e == at) {
                        struct slot *z = &s[r * cols + at];
                        z->span = 1;
                        z->shade = q.shade;
                        z->vjoin = q.vjoin;
                        z->high = q.high, z->va = q.va;
                        slot_add(z, slot_empty(d, q.p[0]));
                    }
                }
                s[r * cols + to] = q;
            }
        if (cut) {
            for (int i = col; i + cut < t->ncol; i++) t->w[i] = t->w[i + cut];
        } else {
            float w = t->w[what == RT_COL_LEFT ? col : col2];
            for (int i = t->ncol; i > at; i--) t->w[i] = t->w[i - 1];
            t->w[at] = w;
            float sum = 0, full = d->pw - d->ml - d->mr;
            for (int i = 0; i < cols; i++) sum += t->w[i];
            if (sum > full)
                for (int i = 0; i < cols; i++) t->w[i] *= full / sum;
        }
        free(g.s);
        g.s = s;
        g.cols = t->ncol = cols;
        want_c = cut ? MIN(col, cols - 1) : at;
    } else if (what == RT_DEL_ROW) {
        grid_rows(&g, row, row - row2 - 1);
        want_r = MIN(row, g.rows - 1);
    } else if (what == RT_JOIN && one) {  // a joined cell is split again
        struct slot *s = SLOT(&g, row, col);
        for (int r = row + 1; r < rows && SLOT(&g, r, col)->vjoin && SLOT(&g, r, col)->span == s->span; r++) {
            SLOT(&g, r, col)->vjoin = false;
            SLOT(&g, r, col)->span = 1;
        }
        s->span = 1;
        s->vjoin = false;
    } else if (what == RT_JOIN) {
        for (bool more = true; more;) {
            more = false;
            for (int r = row; r <= row2; r++)
                for (int c = 0; c < g.cols; c++) {
                    struct slot *q = SLOT(&g, r, c);
                    if (!q->n || c > col2 || c + q->span <= col) continue;
                    if (c < col) {
                        col = c;
                        more = true;
                    }
                    if (c + q->span - 1 > col2) {
                        col2 = c + q->span - 1;
                        more = true;
                    }
                }
        }
        struct slot *top = SLOT(&g, row, col);
        for (int r = row; r <= row2; r++) {
            struct slot *f = SLOT(&g, r, col);
            for (int c = col; c <= col2; c++) {
                struct slot *q = SLOT(&g, r, c);
                if (q == top) continue;
                struct para *like = q->n && c == col ? slot_empty(d, q->p[0]) : NULL;
                for (int i = 0; i < q->n; i++)
                    if (q->p[i]->n) {
                        if (top->n == 1 && !top->p[0]->n) {
                            rp_free(top->p[0]);
                            top->n = 0;
                        }
                        slot_add(top, q->p[i]);
                    } else rp_free(q->p[i]);
                q->n = 0;
                if (like) slot_add(q, like);
            }
            f->span = col2 - col + 1;
            f->shade = top->shade;
            f->vjoin = r > row;
        }
        want_c = col;
    } else {
        bool on = o->a.head;
        if (what == RT_LINES) t->lines = !t->lines;
        if (what == RT_FIT) rd_fit(d, id);
        if (what >= RT_LEFT && what <= RT_RIGHT)
            t->at = what == RT_LEFT ? A_LEFT : what == RT_CENTER ? A_CENTER : A_RIGHT, t->left = 0;
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < g.cols; c++) {
                struct slot *s = SLOT(&g, r, c);
                if (!s->n) continue;
                bool chosen = r >= row && r <= row2 && c >= col && c <= col2;
                if (what == RT_SHADE && chosen) s->shade = shade_;
                if (what >= RT_TOP && what <= RT_BOTTOM && chosen)
                    s->va = what == RT_MIDDLE ? VC_MIDDLE : what == RT_BOTTOM ? VC_BOTTOM : VC_TOP;
                if (what == RT_HEAD && !r) {
                    s->shade = on ? 0 : RGB(0xEEF1F6);
                    for (int i = 0; i < s->n; i++) {
                        struct para *p = s->p[i];
                        p->a.head = !on;
                        for (int k = 0; k < p->nr; k++)
                            p->r[k].a.fl = on ? p->r[k].a.fl & ~C_BOLD : p->r[k].a.fl | C_BOLD;
                        tidy(p);
                    }
                }
            }
    }
    v = grid_write(d, &g, &n);
    put_paras(d, x, y - x, v, n);
    free(v);
    d->c = (struct rpos){ x, 0 };
    for (int i = x; i < x + n; i++)
        if (d->p[i]->a.row == want_r && d->p[i]->a.col <= want_c) d->c.p = i;
    d->a = d->c;
    d->typing = false;
    d->reveal = true;
}

static bool table_tab(struct rdoc *d, bool back) {
    struct para *o = d->p[d->c.p];
    if (!o->a.tbl) return false;
    int i = d->c.p;
    if (back) {
        while (i > 0 && (same_cell(d->p[i], o) || (hidden(d->p[i]) && d->p[i]->a.tbl == o->a.tbl))) i--;
        if (d->p[i]->a.tbl != o->a.tbl) return true;
        while (i > 0 && same_cell(d->p[i - 1], d->p[i])) i--;
    } else {
        while (i < d->np && (same_cell(d->p[i], o) || (hidden(d->p[i]) && d->p[i]->a.tbl == o->a.tbl))) i++;
        if (i >= d->np || d->p[i]->a.tbl != o->a.tbl) {
            rd_table_do(d, RT_ROW_BELOW, 0);
            for (i = d->c.p; i > 0 && d->p[i - 1]->a.tbl == o->a.tbl && d->p[i - 1]->a.row == d->p[d->c.p]->a.row;
                i--) {}
        }
    }
    int e = i;
    while (e + 1 < d->np && same_cell(d->p[e + 1], d->p[i])) e++;
    rd_select(d, (struct rpos){ i, 0 }, (struct rpos){ e, d->p[e]->n });
    return true;
}

// ---- search -------------------------------------------------------------------------------------
static int low(u32 c) {
    return c < 128 ? tolower(c)
        : (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)
        ? (int)c + 32
        : (int)c;
}

static int match_at(const char *s, const char *q, bool cased) {
    const char *a = s;
    while (*q) {
        u32 x, y;
        int n = utf8_get(a, &x), m = utf8_get(q, &y);
        if (!n || (cased ? x != y : low(x) != low(y))) return 0;
        a += n;
        q += m;
    }
    return a - s;
}

int rd_find(struct rdoc *d, const char *q, int dir, bool cased, bool from_start) {
    if (!*q) return 0;
    int n = 0, m;
    struct rpos f, t, first = { -1, 0 }, before = { -1, 0 }, last = { -1, 0 }, after = { -1, 0 };
    range(d, &f, &t);
    int ml = 0, bl = 0, al = 0, ll = 0;
    struct rpos from = from_start ? (struct rpos){ 0, 0 } : dir > 0 ? t : f;
    for (int i = 0; i < d->np; i++)
        for (int k = 0; k < d->p[i]->n;) {
            if (!(m = match_at(d->p[i]->s + k, q, cased))) {
                k++;
                continue;
            }
            struct rpos at = { i, k };
            n++;
            if (first.p < 0) {
                first = at;
                ml = m;
            }
            last = at;
            ll = m;
            if (cmp(at, from) < 0) {
                before = at;
                bl = m;
            } else if (after.p < 0) {
                after = at;
                al = m;
            }
            k += m;
        }
    if (!n || !dir) return n;
    struct rpos g = dir > 0 ? after : before;
    int gl = dir > 0 ? al : bl;
    if (g.p < 0) {
        g = dir > 0 ? first : last;
        gl = dir > 0 ? ml : ll;
    }
    rd_select(d, g, (struct rpos){ g.p, g.i + gl });
    return n;
}

bool rd_replace(struct rdoc *d, const char *with) {
    if (!rd_some(d)) return false;
    struct cattr a = rd_look(d);
    struct rpos f, t;
    range(d, &f, &t);
    rd_delete(d);
    d->type = a;
    d->typing = true;
    rd_insert(d, with, -1);
    return true;
}

int rd_words(const struct rdoc *d, bool sel, int *letters) {
    char *t = rd_text(d, sel);
    int n = 0, l = 0;
    bool in = false;
    for (u8 *s = (u8 *)t; *s; s++) {
        bool w = *s > ' ';
        if (w && !in) n++;
        in = w;
        if ((*s & 0xC0) != 0x80 && *s != '\n') l++;
    }
    free(t);
    if (letters) *letters = l;
    return n;
}

int rd_link_box(struct rdoc *d, int want, struct rect *o, const char **url) {
    rd_layout(d);
    int seen = 0;
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        int to = 0;
        for (int r = 0; r < p->nr; r++) {
            int from = to;
            to += p->r[r].n;
            int l = p->r[r].a.link;
            if (!l || l > d->nlink) continue;
            for (int k = 0; k < p->nl; k++) {
                struct rline *e = &p->l[k];
                if (e->b <= from || e->a >= to || seen++ < want) continue;
                float x0 = x_of(d, p, e, MAX(from, e->a)), x1 = x_of(d, p, e, MIN(to, e->b));
                *o = R(p->x + x0, e->y, x1 - x0, e->h);
                *url = d->link[l - 1];
                return seen;
            }
        }
    }
    return 0;
}

const char *rd_link_at(struct rdoc *d, struct rpos q) {
    struct para *p = d->p[q.p];
    if (!p->n) return NULL;
    struct cattr a = run_at(p, MIN(q.i, p->n - 1));
    if (!a.link && q.i) a = run_at(p, q.i - 1);
    return a.link && a.link <= d->nlink ? d->link[a.link - 1] : NULL;
}

// ---- drawing ------------------------------------------------------------------------------------
static void tab_draw(
    struct canvas *c, const struct rdoc *d, const struct seg *q, float sx, float base, float px, float z, color col) {
    int face = rd_face(d, &q->at);
    float s = size_of(&q->at), thick = MAX(s * z * 0.06f, 0.6f);
    if (q->at.fl & C_UNDER || q->lead == TL_LINE) fill(c, R(sx, base + s * z * 0.11f, q->w * z, thick), col);
    if (q->lead != TL_DOTS && q->lead != TL_DASHES) return;
    char t[400];
    const char *one = q->lead == TL_DOTS ? "." : "-";
    float step = MAX(text_wn(face, s, one, 1), 0.5f),
          a = ceilf((q->x + step * 0.6f) / step) * step;  // they stand below each other in all lines
    int n = CLAMP((int)floorf((q->x + q->w - step * 0.6f - a) / step), 0, (int)sizeof(t));
    memset(t, *one, n);
    if (n) text_n(c, face, s * z, px + a * z, base - font_asc(face, s * z), t, n, col);
}

static void edges_draw(struct canvas *c, struct rdoc *d, int i, int k, float px, float y, float z,
    color ink) {  // the lines around line k of a paragraph
    const struct para *p = d->p[i];
    const struct pattr *a = &p->a;
    const struct rline *l = &p->l[k];
    float w = a->ewide / 4.0f, e = a->eroom,
          in = MIN(indent(d, p) - (a->list ? hang_of(d, p) : 0), indent(d, p) + (a->list ? 0 : a->first));
    float x0 = in - (a->edge & EDGE_LEFT ? e + w : 0), x1 = p->lw - a->right + (a->edge & EDGE_RIGHT ? e + w : 0);
    float up = !k ? edge_room(d, i, EDGE_TOP) : 0, dn = k == p->nl - 1 ? edge_room(d, i, EDGE_BOTTOM) : 0;
    color col = a->ecol ? a->ecol : ink;
    float gap = 0;  // the sides go on to the next paragraph with the same lines
    if (k == p->nl - 1 && !dn && i + 1 < d->np && same_edge(d, i, i + 1) && d->p[i + 1]->nl &&
        d->p[i + 1]->l[0].y > l->y)
        gap = MIN(d->p[i + 1]->l[0].y - l->y - l->h, 60);
    float y0 = l->y - up, h = l->h + up + dn + MAX(gap, 0), thin = MAX(w * z, 0.6f);
    if (up > 0) fill(c, R(px + x0 * z, y + y0 * z, (x1 - x0) * z, thin), col);
    if (dn > 0) fill(c, R(px + x0 * z, y + (l->y + l->h + dn) * z - thin, (x1 - x0) * z, thin), col);
    if (a->edge & EDGE_LEFT) fill(c, R(px + x0 * z, y + y0 * z, thin, h * z), col);
    if (a->edge & EDGE_RIGHT) fill(c, R(px + x1 * z - thin, y + y0 * z, thin, h * z), col);
}

static void para_draw(struct canvas *c, struct rdoc *d, int i, float x, float y, float z, float from, float to,
    color ink, bool sel, struct rpos f, struct rpos t) {
    struct para *p = d->p[i];
    if (!p->nl) return;
    float bottom = p->l[p->nl - 1].y + p->l[p->nl - 1].h;
    if (p->l[0].y > to + 40 || bottom < from - 40) return;
    float px = x + p->x * z;
    for (int k = 0; k < p->nl; k++) {
        struct rline *l = &p->l[k];
        if (l->y > to || l->y + l->h < from) continue;
        float ly = y + l->y * z, lh = l->h * z, base = ly + l->asc * z;
        if (p->a.edge && !(p->a.tbl && d->only_table)) edges_draw(c, d, i, k, px, y, z, ink);
        if (p->a.shade && !p->a.tbl && d->office) {
            float e = p->a.edge & (EDGE_LEFT | EDGE_RIGHT) ? p->a.eroom : 0,
                  in = MIN(indent(d, p) - (p->a.list ? hang_of(d, p) : 0), indent(d, p) + (p->a.list ? 0 : p->a.first));
            float up = k               ? 0
                : p->a.edge & EDGE_TOP ? p->a.eroom
                                       : 0,
                  dn = k == p->nl - 1 && p->a.edge & EDGE_BOTTOM ? p->a.eroom : 0;
            fill(c, R(px + (in - e) * z, ly - up * z, (p->lw - in - p->a.right + 2 * e) * z, lh + (up + dn) * z),
                p->a.shade);
        } else if (p->a.shade && !p->a.tbl) {
            float up = !k && !(i && d->p[i - 1]->a.shade == p->a.shade && !d->p[i - 1]->a.tbl) ? 4 : 0,
                  dn = k == p->nl - 1 && !(i + 1 < d->np && d->p[i + 1]->a.shade == p->a.shade && !d->p[i + 1]->a.tbl)
                ? 4
                : 0;
            fill(c,
                R(px + (indent(d, p) - 8) * z, ly - up * z, (p->lw - indent(d, p) - p->a.right + 16) * z,
                    lh + (up + dn) * z),
                p->a.shade);
        }
        if (p->a.rule) {
            line(c, px, ly + lh / 2, px + p->lw * z, ly + lh / 2, 1 * z, alpha(ink, 0.35f));
            if (sel && i >= f.p && i <= t.p) fill(c, R(px, ly, p->lw * z, lh), alpha(T.accent, 0.25f));
            continue;
        }
        int n;
        struct seg *s = segments(d, p, l, &n);
        for (int g = 0; g < n; g++)
            if (s[g].at.hi) fill(c, R(px + s[g].x * z, ly, s[g].w * z, lh), s[g].at.hi);
        if (sel && i >= f.p && i <= t.p) {
            int a = i == f.p ? MAX(f.i, l->a) : l->a, b = i == t.p ? MIN(t.i, l->b) : l->b;
            bool more = i < t.p && k == p->nl - 1;
            if (a < b || (more && a <= l->b)) {
                float x0 = x_of(d, p, l, a), x1 = x_of(d, p, l, b) + (more ? 4 : 0);
                fill(c, R(px + x0 * z, ly, (x1 - x0) * z, lh), alpha(T.accent, 0.3f));
            }
            s = segments(d, p, l, &n);
        }
        if (!k && p->a.list) {
            struct cattr a = p->r[0].a;  // the mark stands where the text of the level above begins
            float q = a.size / 2.0f, mx = l->x - p->wide - (p->mw > 0 ? p->mw : hang_of(d, p));
            if (p->a.list == LS_CHECK) {
                float e = q * 0.95f * z;
                struct rect b = R(px + MIN(mx, l->x - q * 1.2f) * z, base - e * 0.88f, e, e);
                if (p->a.checked) {
                    round_fill(c, b, e * 0.2f, RGB(0x2F6FED));
                    icon(c, "check", inset(b, e * 0.1f), RGB(0xFFFFFF));
                } else round_line(c, b, e * 0.2f, MAX(1, z), alpha(ink, 0.6f));
            } else {
                const char *m = p->mark;
                int face = p->a.list == LS_BULLET
                    ? F_REG
                    : rd_face(d,
                          p->mw > 0 || (d->st[p->a.style].outline && !p->a.tbl) ? &a
                                                                                : &(struct cattr){ .font = a.font });
                if (d->mark) a.col = d->mark;
                text(c, face, q * z, px + mx * z, base - font_asc(face, q * z), m, a.col ? a.col : ink);
            }
        }
        for (int g = 0; g < n; g++) {
            struct seg *q = &s[g];
            float sx = px + q->x * z;
            if (p->s[q->a] == '\v') continue;
            if (p->s[q->a] == '\t') {
                if (q->w > 1 && (q->lead || q->at.fl & C_UNDER))
                    tab_draw(c, d, q, sx, base, px, z, q->at.col ? q->at.col : ink);
                continue;
            }
            if (q->at.pic) {
                struct rpic *m = pic_of(d, q->at);
                float h;
                pic_width(d, q->at, p->lw - indent(d, p) - p->a.right, &h);
                if (m) pm_draw(c, m->data, m->n, R(sx, base - h * z, q->w * z, h * z), NULL, 1);
                continue;
            }
            int face = rd_face(d, &q->at);
            float e = size_of(&q->at) * z,
                  by = base -
                (q->at.fl & C_SUPER        ? q->at.size / 2.0f * z * 0.34f
                        : q->at.fl & C_SUB ? -q->at.size / 2.0f * z * 0.13f
                                           : 0);
            color col = q->at.col ? q->at.col : ink;
            int m = q->b - q->a;
            text_n(c, face, e, sx, by - font_asc(face, e), p->s + q->a, m, col);
            float w = q->w * z;
            if (g == n - 1 && l->gap == 0) {
                int b = q->b;
                while (b > q->a && p->s[b - 1] == ' ') b--;
                if (b < q->b && k < p->nl - 1) w = text_wn(face, e, p->s + q->a, b - q->a);
            }
            if (q->at.fl & C_UNDER) fill(c, R(sx, by + e * 0.11f, w, MAX(e * 0.06f, 0.6f)), col);
            if (q->at.fl & C_STRIKE) fill(c, R(sx, by - e * 0.30f, w, MAX(e * 0.06f, 0.6f)), col);
        }
    }
}

void rd_draw(struct canvas *c, struct rdoc *d, float x, float y, float z, float from, float to, bool marks) {
    rd_layout(d);
    struct rpos f, t;
    range(d, &f, &t);
    bool sel = marks && rd_some(d);
    color ink = d->ink ? d->ink : RGB(0x14171F);
    for (int i = 0; i < d->ncell; i++) {
        struct rcell *k = &d->cell[i];
        if (k->r.y > to || k->r.y + k->r.h < from) continue;
        if (k->shade) fill(c, R(x + k->r.x * z, y + k->r.y * z, k->r.w * z, k->r.h * z), k->shade);
    }
    for (int i = 0; i < d->ncell; i++) {
        struct rcell *k = &d->cell[i];
        if (k->r.y > to || k->r.y + k->r.h < from) continue;
        struct rtable *g = rd_table(d, k->tbl);
        if (!g || (!g->lines && !marks)) continue;
        color q = g->lines ? rd_grid(d, g) : alpha(ink, 0.08f);
        float w = 0.75f * z, x0 = x + k->r.x * z, y0 = y + k->r.y * z, x1 = x0 + k->r.w * z, y1 = y0 + k->r.h * z;
        if (!k->vjoin) line(c, x0, y0, x1, y0, w, q);
        if (!k->more) line(c, x0, y1, x1, y1, w, q);
        line(c, x0, y0, x0, y1, w, q);
        line(c, x1, y0, x1, y1, w, q);
    }
    for (int i = 0; i < d->np; i++)
        if (!hidden(d->p[i])) para_draw(c, d, i, x, y, z, from, to, ink, sel, f, t);
    for (int k = 0; k < d->ncell; k++)  // header rows on the other pages
        if (d->cell[k].dy > 0 && d->cell[k].r.y <= to && d->cell[k].r.y + d->cell[k].r.h >= from)
            for (int i = d->cell[k].p0; i < d->cell[k].p1; i++)
                para_draw(
                    c, d, i, x, y + d->cell[k].dy * z, z, from - d->cell[k].dy, to - d->cell[k].dy, ink, false, f, t);
    if (marks && d->a.p == d->c.p && abs(d->a.i - d->c.i) == 3) {
        struct rpos a = d->a.i < d->c.i ? d->a : d->c;
        if (run_at(d->p[a.p], a.i).pic) {
            struct para *p = d->p[a.p];
            struct rline *l = &p->l[line_of(p, a.i, false)];
            float h, w = pic_width(d, run_at(p, a.i), p->lw - indent(d, p) - p->a.right, &h),
                     sx = x + (p->x + x_of(d, p, l, a.i)) * z, sy = y + (l->y + l->asc - h) * z;
            round_line(c, R(sx - 1, sy - 1, w * z + 2, h * z + 2), 0, 2, T.accent);
            for (int k = 0; k < 4; k++) {
                struct rect b = R(sx + (k & 1 ? w * z : 0) - 5, sy + (k & 2 ? h * z : 0) - 5, 10, 10);
                round_fill(c, b, 5, RGB(0xFFFFFF));
                round_line(c, b, 5, 2, T.accent);
            }
        }
    }
}

// ---- mouse and keys -----------------------------------------------------------------------------
// a picture under the pointer
static bool over_pic(struct rdoc *d, float x, float y, float slack, struct rpos *at, struct rect *box_) {
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        if (!p->nl || p->l[0].y > y + slack || p->l[p->nl - 1].y + p->l[p->nl - 1].h < y - slack) continue;
        for (int k = 0; k < p->nl; k++) {
            int n;
            struct seg *s = segments(d, p, &p->l[k], &n);
            for (int g = 0; g < n; g++)
                if (s[g].at.pic) {
                    float h;
                    pic_width(d, s[g].at, p->lw - indent(d, p) - p->a.right, &h);
                    struct rect r = R(p->x + s[g].x, p->l[k].y + p->l[k].asc - h, s[g].w, h);
                    if (inside(inset(r, -slack), x, y)) {
                        *at = (struct rpos){ i, s[g].a };
                        *box_ = r;
                        return true;
                    }
                }
        }
    }
    return false;
}

static struct rpic *resizable(struct rdoc *d, struct rpos at) {
    struct rpic *k = pic_of(d, run_at(d->p[at.p], at.i));
    return k;
}

static void autoformat(struct rdoc *d) {  // "- ", "1. ", "[] " and "# " at the start of a paragraph
    struct para *p = d->p[d->c.p];
    if (p->a.list || p->a.style == S_CODE || d->c.i > 5) return;
    static const struct {
        const char *s;
        int list, style, on;
    } F[] = { { "- ", LS_BULLET, 0, 0 }, { "* ", LS_BULLET, 0, 0 }, { "1. ", LS_NUMBER, 0, 0 },
        { "1) ", LS_NUMBER, 0, 0 }, { "[] ", LS_CHECK, 0, 0 }, { "[ ] ", LS_CHECK, 0, 0 }, { "[x] ", LS_CHECK, 0, 1 },
        { "# ", 0, S_H1, 0 }, { "## ", 0, S_H2, 0 }, { "### ", 0, S_H3, 0 }, { "> ", 0, S_QUOTE, 0 } };
    for (int i = 0; i < LEN(F); i++) {
        int n = strlen(F[i].s);
        if (d->c.i != n || strncmp(p->s, F[i].s, n) || F[i].style >= d->nst || (F[i].style && p->a.style)) continue;
        rd_group(d);
        struct para *q = rp_copy(p);
        cut_text(q, 0, n);
        put_paras(d, d->c.p, 1, &q, 1);
        d->c.i = d->a.i = 0;
        d->typing = false;
        struct paras k = { F[i].list ? RP_LIST | RP_CHECK : RP_STYLE,
            { .list = F[i].list, .style = F[i].style, .checked = F[i].on } };
        each_para(d, paras_in, &k);
        return;
    }
}

bool rd_view(struct ui *u, struct rect r, struct rdoc *d, float x, float y, float z, bool focused) {
    rd_layout(d);
    u32 rev = d->rev;
    float mx = (u->mx - x) / z, my = (u->my - y) / z;
    bool in = inside(r, u->mx, u->my) && u->layer >= u->top_layer;
    static double pressed_at;
    static int clicks;
    static float cx, cy;
    struct rpos at = { 0 };
    struct rect box_ = { 0 };
    if (in && !d->drag) {
        u->cursor = CUR_TEXT;
        int col = -1, row = -1;
        u32 id = 0;
        float high = 0;
        for (int i = 0; i < d->ncell; i++) {
            struct rcell *k = &d->cell[i];
            if (my >= k->r.y && my < k->r.y + k->r.h && fabsf(mx - k->r.x - k->r.w) * z < 4) {
                col = k->col + k->span - 1;
                id = k->tbl;
            } else if (!d->only_table && !k->more && !k->dy && mx >= k->r.x && mx < k->r.x + k->r.w &&
                fabsf(my - k->r.y - k->r.h) * z < 3.2f)
                row = k->row, id = k->tbl, high = k->r.h;
        }
        if (col >= 0) row = -1;
        bool pic = over_pic(d, mx, my, 7 / z, &at, &box_),
             corner = pic && (fabsf(mx - box_.x) < 8 / z || fabsf(mx - box_.x - box_.w) < 8 / z) &&
            (fabsf(my - box_.y) < 8 / z || fabsf(my - box_.y - box_.h) < 8 / z),
             marked =
                 pic && d->a.p == at.p && d->c.p == at.p && MIN(d->a.i, d->c.i) == at.i && abs(d->a.i - d->c.i) == 3;
        if (corner && marked && !d->ro)
            u->cursor = (mx < box_.x + box_.w / 2) == (my < box_.y + box_.h / 2) ? CUR_NWSE : CUR_NESW;
        else if (col >= 0 && !d->ro) u->cursor = CUR_EW;
        else if (row >= 0 && !d->ro) u->cursor = CUR_NS;
        else if (pic) u->cursor = CUR_ARROW;
        else if (u->mods & M_CTRL && rd_link_at(d, rd_hit(d, mx, my))) u->cursor = CUR_HAND;
        if (u->pressed) {
            d->want = -1;
            if (u->t - pressed_at < P.dbl_ms / 1000.0 && hypotf(u->mx - cx, u->my - cy) < 5) clicks++;
            else clicks = 1;
            pressed_at = u->t;
            cx = u->mx;
            cy = u->my;
            if (corner && marked && !d->ro) {
                d->drag = 4;
                d->d0 = at;
                d->rw = box_.w;
                d->rh = box_.h;
                struct rpic k = *resizable(d, at);
                rd_group(d);
                struct para *p = rp_copy(d->p[at.p]);
                struct chars q = { 0 };
                (void)q;
                int n = pic_add(d, k);
                int g = 0;
                for (int i = 0, b = 0; i < p->nr; i++) {
                    if (b == at.i || (b < at.i && b + p->r[i].n > at.i)) {
                        g = i;
                        break;
                    }
                    b += p->r[i].n;
                }
                if (p->r[g].n == 3) p->r[g].a.pic = n;
                put_paras(d, at.p, 1, &p, 1);
                d->d1 = (struct rpos){ n, mx < box_.x + box_.w / 2 };
            } else if (col >= 0 && !d->ro) {
                rd_group(d);
                put_paras(d, d->c.p, 0, NULL, 0);
                d->drag = 3;
                d->d0 = (struct rpos){ (int)id, col };
                d->rw = mx;
            } else if (row >= 0 && !d->ro) {
                int a = 0, b;
                while (a < d->np && !(d->p[a]->a.tbl == id && d->p[a]->a.row == row)) a++;
                for (b = a; b < d->np && d->p[b]->a.tbl == id && d->p[b]->a.row == row;) b++;
                struct para **v = malloc((b - a + 1) * sizeof(*v));
                if (!v) abort();
                for (int i = a; i < b; i++) v[i - a] = rp_copy(d->p[i]);
                rd_group(d);
                put_paras(d, a, b - a, v, b - a);
                free(v);
                d->drag = 5;
                d->d0 = (struct rpos){ a, b };
                d->rw = my, d->rh = high;
            } else if (pic && box_.w > 0 && inside(box_, mx, my)) {
                rd_select(d, at, (struct rpos){ at.p, at.i + 3 });
                d->reveal = false;
            } else {
                struct rpos q = rd_hit(d, mx, my);
                struct para *p = d->p[q.p];
                const char *url = u->mods & M_CTRL ? rd_link_at(d, q) : NULL;
                if (url) {
                    launch(sfmt("browser %s", shell_quote(url)));
                } else if (p->a.list == LS_CHECK && !d->ro && mx < p->x + indent(d, p) - 1 &&
                    mx > p->x + indent(d, p) - MAX(20, hang_of(d, p)) - 3) {
                    rd_group(d);
                    struct para *n = rp_copy(p);
                    n->a.checked = !n->a.checked;
                    put_paras(d, q.p, 1, &n, 1);
                } else if (clicks == 2) {
                    struct rpos a = q, b = q;
                    if (q.i < p->n || q.i) {
                        int k = class_of(p, MIN(q.i, p->n - 1));
                        while (a.i && class_of(p, utf8_prev(p->s, a.i)) == k) a.i = utf8_prev(p->s, a.i);
                        while (b.i < p->n && class_of(p, b.i) == k) b = next_pos(d, b);
                    }
                    rd_select(d, a, b);
                    d->drag = 2;
                    d->d0 = a;
                    d->d1 = b;
                } else if (clicks >= 3) {
                    rd_select(d, (struct rpos){ q.p, 0 }, (struct rpos){ q.p, p->n });
                    d->drag = 0;
                } else {
                    go(d, q, u->mods & M_SHIFT);
                    d->drag = 1;
                    d->want = -1;
                }
                d->reveal = false;
            }
            d->blink = u->t;
        }
    }
    if (d->drag) {
        if (d->drag <= 2) {
            struct rpos q = rd_hit(d, mx, my);
            if (d->drag == 2) {
                bool back = cmp(q, d->d0) < 0;
                struct para *p = d->p[q.p];
                if (cmp(q, d->d0) >= 0 && cmp(q, d->d1) <= 0) {
                    d->a = d->d0;
                    d->c = d->d1;
                } else {
                    while (
                        back ? q.i > 0 && class_of(p, utf8_prev(p->s, q.i)) == 1 : q.i < p->n && class_of(p, q.i) == 1)
                        q = back ? prev_pos(d, q) : next_pos(d, q);
                    d->a = back ? d->d1 : d->d0;
                    d->c = q;
                }
            } else if (cmp(q, d->c)) {
                d->c = q;
                d->typing = false;
            }
            if (u->my < r.y || u->my > r.y + r.h) {
                d->reveal = true;
                ui_wake(u, 0.05);
            }
        } else if (d->drag == 3) {
            u->cursor = CUR_EW;
            struct rtable *t = rd_table(d, d->d0.p);
            int c = d->d0.i;
            if (t && c < t->ncol) {
                float dx = mx - d->rw;
                if (c + 1 < t->ncol) dx = clampf(dx, 20 - t->w[c], t->w[c + 1] - 20);
                else dx = MAX(dx, 20 - t->w[c]);
                t->w[c] += dx;
                if (c + 1 < t->ncol) t->w[c + 1] -= dx;
                d->rw += dx;
                d->stale = true;
                d->rev++;
            }
        } else if (d->drag == 5) {
            u->cursor = CUR_NS;
            int high = (int)roundf(clampf(d->rh + my - d->rw, 2, MAX(d->ph - d->mt - d->mb, 40)) * 2);
            for (int i = d->d0.p; i < d->d0.i && i < d->np; i++)
                if (fabsf(my - d->rw) > .5f && d->p[i]->a.high != high)
                    d->p[i]->a.high = high, d->stale = true, d->rev++;
        } else if (d->drag == 4) {
            struct rpic *k = &d->pic[d->d1.p - 1];
            rd_layout(d);
            struct para *p = d->p[d->d0.p];
            float left = p->nl ? p->x + x_of(d, p, &p->l[line_of(p, d->d0.i, false)], d->d0.i) : 0,
                  w = d->d1.i ? d->rw + (left + 0 - mx) : mx - left;
            w = clampf(w, 12, d->pw - d->ml - d->mr);
            k->w = w;
            k->h = w * d->rh / d->rw;
            stale(p);
            d->stale = true;
            d->rev++;
        }
        if (!u->down) d->drag = 0;
    }
    if (focused && u->key && !u->key_used) {
        int k = u->key, m = u->mods & (M_SHIFT | M_CTRL | M_ALT | M_SUPER);
        bool sh = m & M_SHIFT, ct = m & M_CTRL, used = true, moved = true;
        int up = u->ch < 128 ? toupper((int)u->ch) : 0;
        if (m & (M_ALT | M_SUPER)) used = false;
        else if (k == KEY_LEFT || k == KEY_RIGHT) {
            int dir = k == KEY_LEFT ? -1 : 1;
            if (rd_some(d) && !sh && !ct) {
                struct rpos f, t;
                range(d, &f, &t);
                go(d, dir < 0 ? f : t, false);
            } else go(d, ct ? word_pos(d, d->c, dir) : dir < 0 ? prev_pos(d, d->c) : next_pos(d, d->c), sh);
            d->want = -1;
        } else if (k == KEY_UP || k == KEY_DOWN) {
            if (ct) {
                struct rpos q = d->c;
                if (k == KEY_UP) {
                    if (q.i) q.i = 0;
                    else if (q.p) {
                        q.p--;
                        q.i = 0;
                    }
                } else if (q.p + 1 < d->np) {
                    q.p++;
                    q.i = 0;
                } else q.i = d->p[q.p]->n;
                go(d, q, sh);
            } else vertical(d, k == KEY_UP ? -1 : 1, 0, sh);
        } else if (k == KEY_PGUP || k == KEY_PGDN) vertical(d, k == KEY_PGUP ? -1 : 1, MAX(40, r.h / z - 60), sh);
        else if (k == KEY_HOME || k == KEY_END) {
            struct rpos q = d->c;
            if (ct) q = k == KEY_HOME ? (struct rpos){ 0, 0 } : (struct rpos){ d->np - 1, d->p[d->np - 1]->n };
            else {
                struct para *p = d->p[q.p];
                struct rline *l = &p->l[line_of(p, q.i, false)];
                q.i = k == KEY_HOME ? l->a : hit_line(d, p, l, 1e6f);
            }
            go(d, q, sh);
            d->want = -1;
        } else if (ct && up == 'A') {
            rd_select(d, (struct rpos){ 0, 0 }, (struct rpos){ d->np - 1, d->p[d->np - 1]->n });
            d->reveal = false;
        } else if (ct && (up == 'C' || (k == KEY_INSERT && !sh))) copy_sel(d);
        else if (d->ro) used = false;
        else if (k == KEY_BACKSPACE) erase(d, -1, ct);
        else if (k == KEY_DELETE && !sh) erase(d, 1, ct);
        else if (ct && (k == KEY_ENTER || k == KEY_KPENTER)) {
            step(d, K_OTHER);
            if (rd_some(d)) rd_delete(d);
            if (d->p[d->c.p]->a.tbl) used = false;
            else {
                if (d->c.i) enter(d, false);
                struct para *p = rp_copy(d->p[d->c.p]);
                p->a.page_break = 1;
                put_paras(d, d->c.p, 1, &p, 1);
                d->reveal = true;
            }
        } else if (k == KEY_ENTER || k == KEY_KPENTER) enter(d, sh);
        else if (k == KEY_TAB && !ct) {
            struct rpos f, t;
            range(d, &f, &t);
            if (table_tab(d, sh)) {
            } else if (f.p != t.p || (d->p[f.p]->a.list && !f.i))
                rd_paras(d, RP_INDENT, (struct pattr){ .left = sh ? -24 : 24 });
            else if (sh) rd_paras(d, RP_INDENT, (struct pattr){ .left = -24 });
            else {
                step(d, K_TYPE);
                rd_insert(d, "\t", 1);
            }
        } else if (ct && up == 'X') {
            copy_sel(d);
            rd_group(d);
            rd_delete(d);
        } else if ((ct && up == 'V') || (sh && k == KEY_INSERT)) paste(d, sh && ct);
        else if (ct && up == 'Z') rd_undo(d, sh);
        else if (ct && up == 'Y') rd_undo(d, true);
        else if (ct && !sh && (up == 'B' || up == 'I' || up == 'U')) {
            int b = up == 'B' ? RC_BOLD : up == 'I' ? RC_ITALIC : RC_UNDER;
            struct cattr a = rd_look(d);
            a.fl ^= b;
            rd_chars(d, b, a);
        } else if (ct && (up == '.' || up == ',') && !sh) {
            int b = up == '.' ? RC_SUPER : RC_SUB;
            struct cattr a = rd_look(d);
            a.fl ^= b;
            rd_chars(d, b, a);
        } else if (ct && !sh && (up == 'L' || up == 'E' || up == 'R' || up == 'J'))
            rd_paras(d, RP_ALIGN,
                (struct pattr){ .align = up == 'L' ? A_LEFT
                        : up == 'E'                ? A_CENTER
                        : up == 'R'                ? A_RIGHT
                                                   : A_JUSTIFY });
        else if (ct && up >= '0' && up <= '4' && !sh) {
            int st = up == '0' ? S_NORMAL : S_H1 + up - '1';
            if (st < d->nst) rd_paras(d, RP_STYLE, (struct pattr){ .style = st });
        } else if (!ct && u->ch >= 32 && u->ch != 127) {
            char b[8];
            int n = utf8_put(b, u->ch);
            step(d, K_TYPE);
            if (u->ch == ' ') d->grp++;
            rd_insert(d, b, n);
            if (u->ch == ' ') autoformat(d);
        } else used = false;
        if (used) {
            u->key_used = true;
            if (moved) d->blink = u->t;
            u->again = true;
        }
    }
    if (d->rev != rev) rd_layout(d);
    return d->rev != rev;
}
