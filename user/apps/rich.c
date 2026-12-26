// SPDX-License-Identifier: GPL-3.0-or-later
#include "rich.h"

enum { K_OTHER, K_TYPE, K_ERASE };
static const float PAD = 5, LIST_STEP = 20;  // inside table cells; per list level
#define PIC "\xEF\xBF\xBC"                   // U+FFFC stands for a picture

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

static void in_cell(struct para *p, const struct pattr *a) {
    p->a.tbl = a->tbl;
    p->a.row = a->row;
    p->a.col = a->col;
    p->a.span = a->span;
    p->a.vjoin = a->vjoin;
    p->a.head = a->head;
    if (a->tbl) p->a.shade = a->shade;
}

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
    d->stale = true;
    rd_font(d, "Inter");
    rd_font(d, "Liberation Serif");
    rd_font(d, "JetBrains Mono");
    style(d, "Normal", 11, 0, 0, 0, 0, 7, 1.2f, 0, 0);
    style(d, "Title", 26, 0, C_BOLD, 0, 0, 3, 1.1f, 0, S_SUBTITLE);
    style(d, "Subtitle", 14, 0, 0, RGB(0x667085), 0, 14, 1.15f, 0, 0);
    style(d, "Heading 1", 18, 0, C_BOLD, 0, 16, 5, 1.15f, 1, 0);
    style(d, "Heading 2", 14.5f, 0, C_BOLD, 0, 12, 4, 1.15f, 2, 0);
    style(d, "Heading 3", 12, 0, C_BOLD, 0, 10, 3, 1.15f, 3, 0);
    style(d, "Heading 4", 11, 0, C_BOLD | C_ITALIC, 0, 8, 3, 1.15f, 4, 0);
    style(d, "Quote", 11, 0, C_ITALIC, RGB(0x475467), 2, 9, 1.25f, 0, 0);
    d->st[S_QUOTE].p.left = 18;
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

void rd_free(struct rdoc *d) {
    if (!d) return;
    for (int i = 0; i < d->np; i++) rp_free(d->p[i]);
    for (int i = 0; i < d->nu; i++) undo_free(&d->u[i]);
    for (int i = 0; i < d->nlink; i++) free(d->link[i]);
    for (int i = 0; i < d->npic; i++) {
        bool last = true;
        for (int k = i + 1; k < d->npic; k++)
            if (d->pic[k].data == d->pic[i].data) last = false;
        if (last) {
            free(d->pic[i].data);
            image_free(d->pic[i].im);
        }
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
    d->u = NULL;
    d->nu = d->at = d->saved = 0;
    d->cell = NULL;
    d->ncell = 0;
    d->drag = 0;
    d->stale = true;
    return d;
}

int rd_family(const char *n) {
    static const char *const SERIF[] = { "serif", "times", "georgia", "cambria", "garamond", "palatino", "roman",
        "book", "century", "minion", "didot", "baskerville", "constantia" },
                             *const MONO[] = { "mono", "courier", "consol", "menlo", "code", "terminal", "typewriter" };
    for (int i = 0; i < LEN(MONO); i++)
        if (strcasestr(n, MONO[i])) return 2;
    if (strcasestr(n, "sans")) return 0;
    for (int i = 0; i < LEN(SERIF); i++)
        if (strcasestr(n, SERIF[i])) return 1;
    return 0;
}

int rd_font(struct rdoc *d, const char *name) {
    for (int i = 0; i < d->nfont; i++)
        if (!strcasecmp(d->font[i], name)) return i;
    if (d->nfont == LEN(d->font)) return rd_family(name);
    snprintf(d->font[d->nfont], sizeof(d->font[0]), "%s", name);
    return d->nfont++;
}

int rd_face(const struct rdoc *d, const struct cattr *a) {
    static const u8 F[3][4] = { { F_REG, F_BOLD, F_ITALIC, F_BOLDITALIC },
        { F_SERIF, F_SERIFBOLD, F_SERIFITALIC, F_SERIFBOLDITALIC }, { F_MONO, F_MONOBOLD, F_MONO, F_MONOBOLD } };
    return F[a->font < 3 ? a->font : a->font < d->nfont ? rd_family(d->font[a->font]) : 0][a->fl & 3];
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
    for (int i = 0; i < d->npic; i++)
        if (d->pic[i].n == n && !memcmp(d->pic[i].data, data, n)) {
            struct rpic k = d->pic[i];
            k.w = w > 0 ? w : k.im->w * 0.75f;
            k.h = w > 0 ? h : k.im->h * 0.75f;
            return pic_add(d, k);
        }
    struct image *m = image_decode(data, n);
    if (!m) return 0;
    struct rpic k = { .im = m, .data = malloc(n), .n = n, .w = w, .h = h };
    memcpy(k.data, data, n);
    snprintf(k.ext, sizeof(k.ext), "%s", ext);
    if (w <= 0) {
        k.w = m->w * 0.75f;
        k.h = m->h * 0.75f;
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
    t->pad = PAD;
    return t;
}

static void tables_tidy(struct rdoc *d);

void rd_ready(struct rdoc *d) {
    // the empty paragraph of rd_new()
    if (d->np > 1 && !d->p[0]->n && !d->p[0]->a.tbl && d->p[0]->a.rule == 0 && !d->p[0]->a.style &&
        !d->p[0]->a.page_break) {
        rp_free(d->p[0]);
        memmove(d->p, d->p + 1, --d->np * sizeof(*d->p));
    }
    if (!d->np || (d->p[d->np - 1]->a.tbl && !d->only_table)) rd_push(d, rp_new(d, 0));
    tables_tidy(d);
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

static float indent(const struct rdoc *d, const struct para *p) {
    return p->a.left + (p->a.list ? (d->step > 0 ? d->step : LIST_STEP) * (p->a.level + 1) : 0);
}

// a piece of a line with one look: text, a tab, or a picture
struct seg {
    int a, b;
    float x, w;
    struct cattr at;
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

static struct seg *segments(const struct rdoc *d, const struct para *p, const struct rline *l, int *n) {
    static struct seg *o;
    static int cap;
    int k = 0, at = 0;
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
                w = (floorf((x + 0.5f) / 36) + 1) * 36 - x;
            } else if (c == '\v') {
                e++;
                w = 0;
            } else if (a.pic) {
                e = MIN(from + 3, to);
                w = pic_width(d, a, room, &h);
            } else {
                while (e < to && p->s[e] != '\t' && p->s[e] != '\v')
                    if (p->s[e++] == ' ' && l->gap > 0) break;
                w = text_wn(f, z, p->s + from, e - from);
                if (l->gap > 0 && p->s[e - 1] == ' ') w += l->gap;
            }
            o[k++] = (struct seg){ from, e, x, w, a };
            x += w;
            from = e;
        }
    }
    *n = k;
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

static void finish_line(const struct rdoc *d, struct para *p, int a, int b, float w, float room, bool last) {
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
        int f = rd_face(d, &k);
        float z = k.size / 2.0f;
        asc = MAX(asc, font_asc(f, z));
        desc = MAX(desc, line_h(f, z) - font_asc(f, z));
    }
    float line_ = p->a.line > 0 ? p->a.line : 1;
    bool pic = false;
    for (int r = 0; r < p->nr; r++) pic |= p->r[r].a.pic != 0;
    if (pic) line_ = MIN(line_, 1.1f);
    l->h = (asc + desc) * line_;
    l->asc = asc + (l->h - asc - desc) / 2;
    float ind = indent(d, p) + (p->nl == 0 && !p->a.list ? p->a.first : 0);
    int e = b;
    while (e > a && p->s[e - 1] == ' ') e--;
    if (p->a.align == A_CENTER) ind += (room - w) / 2;
    else if (p->a.align == A_RIGHT) ind += room - w;
    else if (p->a.align == A_JUSTIFY && !last && !memchr(p->s + a, '\t', b - a)) {
        int gaps = 0;
        for (int i = a; i < e; i++) gaps += p->s[i] == ' ';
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
        float room = MAX(12, width - indent(d, p) - p->a.right - (p->nl == 0 && !p->a.list ? p->a.first : 0)), x = 0,
              ink = 0, bx = 0;
        int start = i, brk = -1, j = i, end = -1, r = 0, at = 0;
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
                float ind = indent(d, p) + (p->nl == 0 && !p->a.list ? p->a.first : 0);
                w = (floorf((ind + x + 0.5f) / 36) + 1) * 36 - ind - x;
                if (x + w > room && brk > start) {
                    end = brk;
                    ink = bx;
                    break;
                }
                x += w;
                ink = x;
                j++;
                brk = j;
                bx = x;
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
            if (x + w > room + 0.01f) {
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
            ink = x;
            j = k;
            if (may) {
                brk = j;
                bx = x;
            }
        }
        if (end < 0) end = p->n;
        finish_line(d, p, start, end, ink, room, end >= p->n || forced);
        i = end;
    } while (i < p->n || forced);
}

// ---- places on pages ----------------------------------------------------------------------------
static float page_top(const struct rdoc *d, int page) { return page * (d->ph + d->gap) + d->mt; }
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

static int table_rows(struct rdoc *d, int i, float *y, float width) {
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id);
    struct rtable none = { .id = id, .ncol = 1, .w = { width } };
    if (!t) t = &none;
    float sum = 0;
    for (int k = 0; k < t->ncol; k++) sum += t->w[k];
    float q = sum > width ? width / sum : 1;
    while (i < d->np && d->p[i]->a.tbl == id) {
        int row = d->p[i]->a.row, e = i, from = d->ncell;
        float high = 0;
        while (e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row) {
            int a = e, col = d->p[e]->a.col, span = MAX(1, d->p[e]->a.span);
            float x = d->ml, w = 0;
            for (int k = 0; k < t->ncol; k++)
                if (k < col) x += t->w[k] * q;
                else if (k < col + span) w += t->w[k] * q;
            w = MAX(w, 24);
            float h = 2 * t->pad;
            for (; e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row && d->p[e]->a.col == col; e++) {
                struct para *p = d->p[e];
                lay(d, p, w - 2 * PAD);
                float s = 0;
                for (int k = 0; k < p->nl; k++) s += p->l[k].h;
                p->x = x + PAD;
                p->h = s;
                h += s + (e > a ? MIN(d->p[e - 1]->a.after, 4) : 0);
            }
            cell_add(d, (struct rcell){ a, e, 0, row, col, span, R(x, 0, w, h), d->p[a]->a.shade, d->p[a]->a.vjoin });
            d->cell[d->ncell - 1].tbl = id;
            high = MAX(MAX(high, h), d->only_table && d->p[a]->a.before > 0 ? d->p[a]->a.before : t->minh);
        }
        room_for(d, y, MIN(high, d->ph - d->mt - d->mb));
        for (int k = from; k < d->ncell; k++) {
            struct rcell *c = &d->cell[k];
            c->r.y = *y;
            float at = *y + t->pad + (d->only_table && !t->top ? MAX(0, high - c->r.h) / 2 : 0);
            c->r.h = high;
            for (int m = c->p0; m < c->p1; m++) {
                struct para *p = d->p[m];
                if (m > c->p0) at += MIN(d->p[m - 1]->a.after, 4);
                p->y = at;
                for (int g = 0; g < p->nl; g++) {
                    p->l[g].y = at;
                    at += p->l[g].h;
                }
            }
        }
        *y += high;
        i = e;
    }
    return i;
}

static void number(struct rdoc *d) {
    int n[10] = { 0 };
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        if (i && !same_cell(d->p[i - 1], p)) memset(n, 0, sizeof(n));
        if (!p->a.list) {
            memset(n, 0, sizeof(n));
            continue;
        }
        int l = MIN(p->a.level, 8);
        for (int k = l + 1; k < 10; k++) n[k] = 0;
        if (p->a.list == LS_NUMBER) p->num = ++n[l];
        else n[l] = 0;
    }
}

void rd_layout(struct rdoc *d) {
    if (!d->stale) return;
    d->stale = false;
    d->ncell = 0;
    float w = d->pw - d->ml - d->mr, y = d->mt;
    number(d);
    for (int i = 0; i < d->np;) {
        struct para *p = d->p[i], *b = i ? d->p[i - 1] : NULL;
        if (p->a.tbl) {
            y += b && !b->a.tbl ? MAX(4, b->a.after - 2) : b ? 6 : 0;
            i = table_rows(d, i, &y, w);
            continue;
        }
        lay(d, p, w);
        float h = 0;
        for (int k = 0; k < p->nl; k++) h += p->l[k].h;
        p->x = d->ml;
        p->h = h;
        bool tight = !d->step && b && b->a.list && p->a.list;
        float s = b ? (b->a.tbl ? 8 : tight ? MIN(b->a.after, 3) : b->a.after) + (tight ? 0 : p->a.before) : 0;
        if (b && b->a.style == S_CODE && p->a.style != S_CODE) s += 8;
        if (p->a.page_break && b && d->ph > 0) {
            y = page_top(d, rd_page_of(d, y) + 1);
            s = 0;
        } else {
            float need = p->nl ? p->l[0].h : 0;
            if (d->st[p->a.style].outline || p->a.style == S_TITLE) {
                need = h;
                if (i + 1 < d->np) {
                    struct para *q = d->p[i + 1];
                    if (!q->a.tbl) {
                        lay(d, q, w);
                        need += p->a.after + q->a.before + q->l[0].h * MIN(2, q->nl);
                    } else need += 30;
                }
            }
            float at = y + s;
            bool top = room_for(d, &at, need);
            if (!top || !b) y = at;
            else y = at;
        }
        p->y = y;
        if (p->a.rule) y += 4;
        for (int k = 0; k < p->nl; k++) {
            room_for(d, &y, p->l[k].h);
            if (!k) p->y = y;
            p->l[k].y = y;
            y += p->l[k].h;
        }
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
    } else if (q.p + 1 < d->np) {
        q.p++;
        q.i = 0;
    }
    return q;
}

static struct rpos prev_pos(const struct rdoc *d, struct rpos q) {
    if (q.i > 0) q.i = utf8_prev(d->p[q.p]->s, q.i);
    else if (q.p) {
        q.p--;
        q.i = d->p[q.p]->n;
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
    int f = rd_face(d, &a);
    float as = font_asc(f, z), h = line_h(f, z);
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
    int from = 0, to = d->np;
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
            }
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
                if (!o->nl || m == d->c.p) continue;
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
    v[1]->a.checked = 0;
    v[1]->a.rule = 0;
    int nx = d->st[o->a.style].next;
    if (end && nx != o->a.style) {
        struct pattr k = o->a;
        v[1]->a = d->st[nx].p;
        v[1]->a.style = nx;
        in_cell(v[1], &k);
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
            if (q->a.list) q->a.list = q->a.level = 0;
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
        in_cell(p, &was);
        p->a.page_break = was.page_break;
        tidy(p);
    }
    if (k->what & RP_ALIGN) p->a.align = k->v.align;
    if (k->what & RP_LIST) {
        p->a.list = k->v.list;
        if (!p->a.list) p->a.level = 0;
    }
    if (k->what & RP_LINE) p->a.line = k->v.line;
    if (k->what & RP_BEFORE) p->a.before = MAX(0, k->v.before);
    if (k->what & RP_AFTER) p->a.after = MAX(0, k->v.after);
    if (k->what & RP_BREAK) p->a.page_break = k->v.page_break;
    if (k->what & RP_SHADE) p->a.shade = k->v.shade;
    if (k->what & RP_CHECK) p->a.checked = k->v.checked;
    if (k->what & RP_FIRST) p->a.first = k->v.first;
    if (k->what & RP_INDENT) {
        if (p->a.list) {
            int was = p->a.level;
            p->a.level = CLAMP(was + (k->v.left > 0 ? 1 : -1), 0, 8);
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
            p->a.checked = was.checked;
            p->a.page_break = was.page_break;
            in_cell(p, &was);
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
            in_cell(p, &o->a);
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
    in_cell(p, &d->p[d->c.p]->a);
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
};

struct tgrid {
    struct slot *s;
    int rows, cols;
    u32 id;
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
    struct tgrid g = { .cols = CLAMP(cols, 1, 32), .id = n ? p[0]->a.tbl : 0 };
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
    for (int r = 0; r < g->rows; r++)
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
                a->page_break = 0;
                a->head = s->p[0]->a.head;
                stale(s->p[i]);
                v[k++] = s->p[i];
            }
            free(s->p);
            s->p = NULL;
            s->n = 0;
        }
    free(g->s);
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
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < g.cols; c++) {
                struct slot *s = SLOT(&g, r, c);
                if (!s->n) continue;
                if (what == RT_SHADE && r >= row && r <= row2 && c >= col && c <= col2) s->shade = shade_;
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
        while (i > 0 && same_cell(d->p[i], o)) i--;
        if (d->p[i]->a.tbl != o->a.tbl) return true;
        while (i > 0 && same_cell(d->p[i - 1], d->p[i])) i--;
    } else {
        while (i < d->np && same_cell(d->p[i], o)) i++;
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
static void marker(const struct para *p, char *o) {
    static const char *const B[] = { "•", "◦", "▪" };
    if (p->a.list == LS_BULLET) {
        strcpy(o, B[p->a.level % 3]);
        return;
    }
    int n = p->num, k = p->a.level % 3;
    if (k == 1) {
        char t[8];
        int m = 0;
        for (int v = n; v > 0 && m < 7; v = (v - 1) / 26) t[m++] = 'a' + (v - 1) % 26;
        for (int i = 0; i < m; i++) o[i] = t[m - 1 - i];
        strcpy(o + m, ".");
    } else if (k == 2 && n < 4000) {
        static const struct {
            int v;
            const char *s;
        } M[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" },
            { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
        *o = 0;
        for (int i = 0; i < LEN(M); i++)
            while (n >= M[i].v) {
                strcat(o, M[i].s);
                n -= M[i].v;
            }
        strcat(o, ".");
    } else sprintf(o, "%d.", n);
}

void rd_draw(struct canvas *c, struct rdoc *d, float x, float y, float z, float from, float to, bool marks) {
    rd_layout(d);
    struct rpos f, t;
    range(d, &f, &t);
    bool sel = marks && rd_some(d);
    color ink = d->ink ? d->ink : RGB(0x14171F), grid = mix(luma(ink) < 0.5f ? RGB(0xFFFFFF) : RGB(0), ink, 0.3f);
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
        color q = g->lines ? grid : alpha(ink, 0.08f);
        float w = 0.75f * z, x0 = x + k->r.x * z, y0 = y + k->r.y * z, x1 = x0 + k->r.w * z, y1 = y0 + k->r.h * z;
        if (!k->vjoin) line(c, x0, y0, x1, y0, w, q);
        line(c, x0, y1, x1, y1, w, q);
        line(c, x0, y0, x0, y1, w, q);
        line(c, x1, y0, x1, y1, w, q);
    }
    for (int i = 0; i < d->np; i++) {
        struct para *p = d->p[i];
        if (!p->nl) continue;
        float bottom = p->l[p->nl - 1].y + p->l[p->nl - 1].h;
        if (p->l[0].y > to + 40 || bottom < from - 40) continue;
        float px = x + p->x * z;
        for (int k = 0; k < p->nl; k++) {
            struct rline *l = &p->l[k];
            if (l->y > to || l->y + l->h < from) continue;
            float ly = y + l->y * z, lh = l->h * z, base = ly + l->asc * z;
            if (p->a.shade && !p->a.tbl) {
                float up = !k && !(i && d->p[i - 1]->a.shade == p->a.shade && !d->p[i - 1]->a.tbl) ? 4 : 0,
                      dn = k == p->nl - 1 &&
                        !(i + 1 < d->np && d->p[i + 1]->a.shade == p->a.shade && !d->p[i + 1]->a.tbl)
                    ? 4
                    : 0;
                fill(c,
                    R(px + (indent(d, p) - 8) * z, ly - up * z, (p->lw - indent(d, p) - p->a.right + 16) * z,
                        lh + (up + dn) * z),
                    p->a.shade);
            }
            if (p->a.style == S_QUOTE) fill(c, R(px + (indent(d, p) - 11) * z, ly, 2.5f * z, lh), alpha(ink, 0.25f));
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
                struct cattr a = p->r[0].a;
                float q = a.size / 2.0f, mx = (indent(d, p) - 6) * z;
                if (p->a.list == LS_CHECK) {
                    float e = q * 0.95f * z;
                    struct rect b = R(px + (indent(d, p) - 16) * z, base - e * 0.88f, e, e);
                    if (p->a.checked) {
                        round_fill(c, b, e * 0.2f, RGB(0x2F6FED));
                        icon(c, "check", inset(b, e * 0.1f), RGB(0xFFFFFF));
                    } else round_line(c, b, e * 0.2f, MAX(1, z), alpha(ink, 0.6f));
                } else {
                    char m[32];
                    marker(p, m);
                    int face = p->a.list == LS_BULLET ? F_REG : rd_face(d, &(struct cattr){ .font = a.font });
                    if (d->mark) a.col = d->mark;
                    float w = text_w(face, q * z, m);
                    text(c, face, q * z, px + mx - w, base - font_asc(face, q * z), m, a.col ? a.col : ink);
                }
            }
            for (int g = 0; g < n; g++) {
                struct seg *q = &s[g];
                float sx = px + q->x * z;
                if (p->s[q->a] == '\t' || p->s[q->a] == '\v') continue;
                if (q->at.pic) {
                    struct rpic *m = pic_of(d, q->at);
                    float h;
                    pic_width(d, q->at, p->lw - indent(d, p) - p->a.right, &h);
                    if (m) draw_image(c, m->im, R(sx, base - h * z, q->w * z, h * z), 0, 1);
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
        int col = -1;
        u32 id = 0;
        for (int i = 0; i < d->ncell; i++) {
            struct rcell *k = &d->cell[i];
            if (my >= k->r.y && my < k->r.y + k->r.h && fabsf(mx - k->r.x - k->r.w) * z < 4) {
                col = k->col + k->span - 1;
                id = k->tbl;
            }
        }
        bool pic = over_pic(d, mx, my, 7 / z, &at, &box_),
             corner = pic && (fabsf(mx - box_.x) < 8 / z || fabsf(mx - box_.x - box_.w) < 8 / z) &&
            (fabsf(my - box_.y) < 8 / z || fabsf(my - box_.y - box_.h) < 8 / z),
             marked =
                 pic && d->a.p == at.p && d->c.p == at.p && MIN(d->a.i, d->c.i) == at.i && abs(d->a.i - d->c.i) == 3;
        if (corner && marked && !d->ro)
            u->cursor = (mx < box_.x + box_.w / 2) == (my < box_.y + box_.h / 2) ? CUR_NWSE : CUR_NESW;
        else if (col >= 0 && !d->ro) u->cursor = CUR_EW;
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
                    mx > p->x + indent(d, p) - 20) {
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
