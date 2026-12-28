// SPDX-License-Identifier: GPL-3.0-or-later
#include "deck.h"

const char *const TRANS[NTR] = { "None", "Fade", "Push", "Wipe", "Zoom" };

// ---- parts of a presentation --------------------------------------------------------------------
struct pict *pict_new(const void *data, size_t n, const char *ext) {
    int w, h;
    if (meta_is(data, n)) {
        size_t m;
        u8 *b = meta_png(data, n, &m, NULL, NULL);
        struct pict *p = b ? pict_new(b, m, "png") : NULL;
        free(b);
        return p;
    }
    if (!image_size(data, n, &w, &h)) return NULL;
    struct pict *p = calloc(1, sizeof(*p));
    p->ref = 1, p->w = w, p->h = h;
    p->data = malloc(n);
    memcpy(p->data, data, n);
    p->n = n;
    snprintf(p->ext, sizeof(p->ext), "%s", ext);
    return p;
}

void pict_free(struct pict *p) {
    if (p && --p->ref < 1) {
        pm_drop(p->data);
        free(p->data);
        free(p);
    }
}

static void chart_free(struct obj *o) {
    if (o->bk) bk_free(o->bk);
    chart_drop(o->ch);
    o->bk = NULL;
    o->ch = NULL;
}

struct obj *obj_new(int kind) {
    struct obj *o = calloc(1, sizeof(*o));
    o->ref = 1;
    o->kind = kind;
    o->op = 1;
    o->scale = 1;
    o->ml = o->mr = 7.2f;
    o->mt = o->mb = 3.6f;
    o->lw = 1.5f;
    memcpy(o->adj, SHAPES[0].a, sizeof(o->adj));
    return o;
}

static struct book *book_clone(struct book *b) {  // charts are small: the values and the formulas are enough
    struct book *n = bk_new();
    struct ws *w = b->s[0];
    struct area u = area_used(w);
    struct ws *to = own_ws(n, 0);
    snprintf(to->name, sizeof(to->name), "%s", w->name);
    for (int r = 0; r <= u.r1; r++)
        for (int c = 0; c <= u.c1; c++) {
            const struct wcell *k = cell_at(w, r, c);
            if (!k || k->t == V_NONE) continue;
            if (k->t == V_FORM) {
                char *s = cell_source(b, 0, r, c);
                cell_type(n, 0, r, c, s);
                free(s);
            } else {
                struct val v = bk_val(b, 0, r, c);
                cell_set(to, r, c, v);
            }
            int x = xf_at(w, r, c);
            if (x) {
                struct cell_look {
                    int x;
                } q = { xf_id(n, (struct xf){ .fmt = fmt_id(n, b->fmt[b->xf[x].fmt]) }) };
                struct wcell *m = cell_own(to, r, c);
                if (m) m->xf = q.x;
            }
        }
    bk_ready(n);
    return n;
}

struct obj *obj_copy(const struct obj *q) {
    struct obj *o = malloc(sizeof(*o));
    *o = *q;
    o->ref = 1;
    if (q->t) o->t = rd_clone(q->t);
    if (q->pic) q->pic->ref++;
    if (q->path) q->path->ref++;
    if (q->bk) o->bk = book_clone(q->bk);
    if (q->ch) o->ch = chart_copy(q->ch);
    return o;
}

void obj_free(struct obj *o) {
    if (!o || --o->ref > 0) return;
    rd_free(o->t);
    pict_free(o->pic);
    path_free(o->path);
    chart_free(o);
    free(o);
}

void obj_add(struct slide *s, struct obj *o) {
    s->o = realloc(s->o, (s->n + 1) * sizeof(*s->o));
    s->o[s->n++] = o;
}

bool obj_empty(const struct obj *o) {
    return o->role && (o->role == RO_PIC ? !o->pic : !o->t || (o->t->np == 1 && !o->t->p[0]->n)) && !o->pic && !o->ch;
}

void slide_title(const struct deck *d, int i, char *o, int n) {
    const struct slide *s = d->s[i];
    const struct obj *b = NULL;
    for (int k = 0; k < s->n && !b; k++)
        if (s->o[k]->role == RO_TITLE && !obj_empty(s->o[k])) b = s->o[k];
    for (int k = 0; k < s->n && !b; k++)
        if (s->o[k]->t && s->o[k]->kind == OB_BOX && s->o[k]->t->p[0]->n) b = s->o[k];
    if (!b) {
        snprintf(o, n, "Slide %d", i + 1);
        return;
    }
    const struct para *p = b->t->p[0];
    for (int k = 0; k < b->t->np && !p->n; k++) p = b->t->p[k];
    int m = MIN(p->n, n - 1);
    while (m > 0 && m < p->n && ((u8)p->s[m] & 0xC0) == 0x80) m--;
    memcpy(o, p->s, m);
    o[m] = 0;
    for (char *c = o; *c; c++)
        if ((u8)*c < 32) *c = ' ';
    if (!*o) snprintf(o, n, "Slide %d", i + 1);
}

struct slide *slide_copy(const struct slide *q) {
    struct slide *s = malloc(sizeof(*s));
    *s = *q;
    s->ref = 1;
    s->th = NULL;
    s->o = malloc((q->n + 1) * sizeof(*s->o));
    for (int i = 0; i < q->n; i++) {
        s->o[i] = q->o[i];
        s->o[i]->ref++;
    }
    if (q->bg.pic) q->bg.pic->ref++;
    if (q->notes) s->notes = rd_clone(q->notes);
    return s;
}

void slide_free(struct slide *s) {
    if (!s || --s->ref > 0) return;
    for (int i = 0; i < s->n; i++) obj_free(s->o[i]);
    free(s->o);
    pict_free(s->bg.pic);
    rd_free(s->notes);
    image_free(s->th);
    free(s);
}

void design_free(struct design *z) {
    if (!z || --z->ref > 0) return;
    for (int i = 0; i < z->nl; i++) {
        struct layout *l = &z->l[i];
        for (int k = 0; k < l->n; k++) obj_free(l->o[k]);
        free(l->o);
        pict_free(l->bg.pic);
    }
    free(z->l);
    free(z);
}

// ---- undo: whole states that share what is the same ---------------------------------------------
static void state_free(struct dstate *s) {
    for (int i = 0; i < s->ns; i++) slide_free(s->s[i]);
    free(s->s);
    design_free(s->dz);
}

static struct dstate state_of(struct deck *d) {
    struct dstate s;
    memcpy(&s, d, sizeof(s));
    s.s = malloc(MAX(1, d->ns) * sizeof(*s.s));
    for (int i = 0; i < d->ns; i++) {
        s.s[i] = d->s[i];
        s.s[i]->ref++;
    }
    s.dz->ref++;
    return s;
}

void deck_touch(struct deck *d) { d->rev++; }

void deck_begin(struct deck *d) {
    while (d->nu > d->at) state_free(&d->u[--d->nu]);
    if (d->nu >= 300) {
        for (int i = 0; i < 50; i++) state_free(&d->u[i]);
        memmove(d->u, d->u + 50, (d->nu -= 50) * sizeof(*d->u));
    }
    d->u = realloc(d->u, (d->nu + 1) * sizeof(*d->u));
    d->u[d->nu++] = state_of(d);
    d->at = d->nu;
    d->id = ++d->ids;
    d->rev++;
}

bool deck_undo(struct deck *d, bool redo) {
    if (redo ? d->at >= d->nu : !d->at) return false;
    struct dstate now;
    memcpy(&now, d, sizeof(now));
    int i = redo ? d->at : d->at - 1;
    struct dstate to = d->u[i];
    d->u[i] = now;
    d->at += redo ? 1 : -1;
    int cur = to.cur;
    memcpy(d, &to, sizeof(to));
    d->cur = CLAMP(redo ? now.cur : cur, 0, d->ns - 1);
    d->rev++;
    return true;
}

void deck_ready(struct deck *d) {
    for (int i = 0; i < d->nu; i++) state_free(&d->u[i]);
    d->nu = d->at = 0;
    d->id = d->saved = ++d->ids;
    d->cur = 0;
    d->rev++;
}

bool deck_dirty(const struct deck *d) { return d->id != d->saved; }

void deck_free(struct deck *d) {
    if (!d) return;
    struct dstate s;
    memcpy(&s, d, sizeof(s));
    state_free(&s);
    for (int i = 0; i < d->nu; i++) state_free(&d->u[i]);
    free(d->u);
    free(d);
}

struct slide *own_slide(struct deck *d, int i) {
    struct slide *s = d->s[i];
    if (s->ref > 1) {
        s->ref--;
        d->s[i] = s = slide_copy(s);
        s->ref = 1;
    }
    s->rev++;
    d->rev++;
    return s;
}

struct obj *own_obj(struct deck *d, int i, int k) {
    struct slide *s = own_slide(d, i);
    struct obj *o = s->o[k];
    if (o->ref > 1) {
        o->ref--;
        s->o[k] = o = obj_copy(o);
    }
    return o;
}

void slide_put(struct deck *d, int at, struct slide *s) {
    d->s = realloc(d->s, (d->ns + 1) * sizeof(*d->s));
    at = CLAMP(at, 0, d->ns);
    memmove(d->s + at + 1, d->s + at, (d->ns - at) * sizeof(*d->s));
    d->s[at] = s;
    d->ns++;
    d->rev++;
}

void slide_drop(struct deck *d, int at) {
    slide_free(d->s[at]);
    memmove(d->s + at, d->s + at + 1, (--d->ns - at) * sizeof(*d->s));
    d->rev++;
}

void slide_move(struct deck *d, int from, int to) {
    struct slide *s = d->s[from];
    memmove(d->s + from, d->s + from + 1, (d->ns - from - 1) * sizeof(*d->s));
    memmove(d->s + to + 1, d->s + to, (d->ns - to - 1) * sizeof(*d->s));
    d->s[to] = s;
    d->rev++;
}

// ---- texts --------------------------------------------------------------------------------------
struct rdoc *box_text(const char *font, float size, int fl, color col, int align, float after, float line_) {
    struct rdoc *t = rd_new();
    t->nst = 1;
    t->ph = 0;
    t->ml = t->mr = t->mt = t->mb = 0;
    t->gap = 0;
    t->even = true;
    struct rstyle *s = &t->st[0];
    memset(s, 0, sizeof(*s));
    strcpy(s->name, "Text");
    s->c = (struct cattr){ .size = size * 2, .font = rd_font(t, font), .fl = fl, .col = col };
    s->p.align = align;
    s->p.after = after;
    s->p.line = line_;
    rp_free(t->p[0]);
    t->p[0] = rp_new(t, 0);
    t->step = 22;
    rd_ready(t);
    return t;
}

struct rdoc *notes_new(void) {
    struct rdoc *t = box_text("Inter", 13, 0, 0, A_LEFT, 4, 1.2f);
    t->step = 18;
    return t;
}

u32 new_uid(void) {
    static u32 n;
    return ++n;
}

const struct layout *lay_of(const struct deck *d, const struct slide *s) {
    return &d->dz->l[CLAMP(s->lay, 0, d->dz->nl - 1)];
}

struct bground bg_of(const struct deck *d, const struct slide *s) { return s->own_bg ? s->bg : lay_of(d, s)->bg; }

color paper_of(const struct deck *d, const struct slide *s) {
    struct bground g = bg_of(d, s);
    return g.pic ? RGB(0x808080) : g.b ? mix(g.a, g.b, 0.5f) : g.a;
}

color ink_of(const struct deck *d, const struct slide *s) {
    color c = lay_of(d, s)->ink;
    if (s->own_bg && !s->bg.pic && fabsf(luma(paper_of(d, s)) - luma(c)) < 0.35f)
        c = luma(paper_of(d, s)) > 0.55f ? RGB(0x14171F) : RGB(0xFFFFFF);
    return c ? c : d->dz->ink;
}

struct obj *obj_text(struct deck *d, struct slide *s, int kind) {
    struct obj *o = obj_new(kind);
    o->t = box_text(d->dz->body, 20, 0, 0, A_LEFT, 0, 1.1f);
    o->t->ink = ink_of(d, s);
    o->t->mark = d->dz->ac[0];
    o->t->lcol = d->dz->link;
    return o;
}

struct obj *place(struct layout *l, int role, int idx, float x, float y, float w, float h, float size, int va,
    int align, color col, const struct design *z) {
    struct obj *o = obj_new(OB_BOX);
    o->role = role;
    o->idx = idx;
    o->x = x;
    o->y = y;
    o->w = w;
    o->h = h;
    o->va = va;
    o->fit = role == RO_PIC || role >= RO_NUM ? FIT_NONE : FIT_SHRINK;
    bool head = role == RO_TITLE, body = role == RO_BODY;
    o->t = box_text(head ? z->head : z->body, size, head ? C_BOLD : 0, col, align, body ? 9 : 0, head ? 1.02f : 1.12f);
    o->t->ink = l->ink;
    o->t->mark = z->ac[0];
    o->t->lcol = z->link;
    if (body) {
        static const float K[9] = { 1, 0.86f, 0.77f, 0.7f, 0.7f, 0.7f, 0.7f, 0.7f, 0.7f };
        for (int i = 0; i < 9; i++) o->t->lsize[i] = roundf(size * K[i]) * 2;
        o->t->st[0].p.list = LS_BULLET;
        rp_free(o->t->p[0]);
        o->t->p[0] = rp_new(o->t, 0);
    }
    l->o = realloc(l->o, (l->n + 1) * sizeof(*l->o));
    l->o[l->n++] = o;
    return o;
}

u16 box_size(const struct rdoc *t, int level) {
    u16 s = t->lsize[CLAMP(level, 0, 8)];
    return s ? s : t->st[0].c.size;
}

// the look of a place: whatever still looks like the old place changes
static void restyle(struct obj *o, const struct obj *q) {
    if (!o->t || !q->t) return;
    struct rdoc *t = o->t;
    const struct rdoc *n = q->t;
    struct rstyle was = t->st[0], now = n->st[0];
    now.c.font = rd_font(t, n->font[n->st[0].c.font]);
    for (int i = 0; i < t->np; i++) {
        struct para *p = t->p[i];
        for (int k = 0; k < p->nr; k++) {
            struct cattr *a = &p->r[k].a;
            if (a->size == box_size(t, p->a.level)) a->size = box_size(n, p->a.level);
            if (a->font == was.c.font) a->font = now.c.font;
            if (a->col == was.c.col) a->col = now.c.col;
            if ((a->fl & 3) == (was.c.fl & 3)) a->fl = (a->fl & ~3) | (now.c.fl & 3);
        }
        if (p->a.align == was.p.align) p->a.align = now.p.align;
        if (!p->a.list == !was.p.list) p->a.list = now.p.list ? p->a.list ? p->a.list : now.p.list : 0;
        if (p->a.after == was.p.after) p->a.after = now.p.after;
        if (p->a.before == was.p.before) p->a.before = now.p.before;
        if (p->a.line == was.p.line) p->a.line = now.p.line;
        p->lw = 0;
    }
    t->st[0] = now;
    memcpy(t->lsize, n->lsize, sizeof(t->lsize));
    t->step = n->step;
    t->ink = n->ink;
    t->mark = n->mark;
    t->lcol = n->lcol;
    t->stale = true;
    t->rev++;
    o->frev = 0;
    o->fw = 0;
    if (!o->own) {
        o->va = q->va;
        o->fit = q->fit;
        o->ml = q->ml;
        o->mr = q->mr;
        o->mt = q->mt;
        o->mb = q->mb;
    }
}

static struct obj *from_place(const struct obj *q) {
    struct obj *o = obj_copy(q);
    if (o->t) {
        while (o->t->np > 1) rp_free(o->t->p[--o->t->np]);
        rp_free(o->t->p[0]);
        o->t->p[0] = rp_new(o->t, 0);
        rd_ready(o->t);
    }
    o->own = false;
    return o;
}

struct slide *slide_new(struct deck *d, int lay) {
    struct slide *s = calloc(1, sizeof(*s));
    s->ref = 1;
    s->uid = new_uid();
    s->lay = lay;
    s->tsec = 0.5f;
    const struct layout *l = lay_of(d, s);
    for (int i = 0; i < l->n; i++)
        if (l->o[i]->role && l->o[i]->role < RO_NUM) obj_add(s, from_place(l->o[i]));
    return s;
}

void obj_size(struct obj *o, float w, float h) {
    w = MAX(w, o->kind == OB_LINE ? 0 : 1);
    h = MAX(h, o->kind == OB_LINE ? 0 : 1);
    if (o->kind == OB_TABLE && o->t && o->t->ntb) {
        struct rtable *g = &o->t->tb[0];
        int rows = 1;
        for (int i = 0; i < o->t->np; i++) rows = MAX(rows, o->t->p[i]->a.row + 1);
        float sum = 0;
        for (int i = 0; i < g->ncol; i++) sum += g->w[i];
        if (sum > 0)
            for (int i = 0; i < g->ncol; i++) g->w[i] *= w / sum;
        if (h != o->h) {
            g->minh = h / rows;
            if (o->h > 0)
                for (int i = 0; i < o->t->np; i++) o->t->p[i]->a.before *= h / o->h;
        }
        for (int i = 0; i < o->t->np; i++) o->t->p[i]->lw = 0;
        o->w = o->t->pw = w;
        o->t->stale = true;
        rd_layout(o->t);
        o->h = o->t->height;
        return;
    }
    o->w = w;
    o->h = h;
}

void turn_xy(float deg, float *x, float *y) {
    float w = deg * (float)M_PI / 180, c = cosf(w), s = sinf(w), a = *x;
    *x = a * c - *y * s;
    *y = a * s + *y * c;
}

void obj_local(const struct obj *o, float *x, float *y) {
    float a = *x - o->x - o->w / 2, b = *y - o->y - o->h / 2;
    if (o->rot) turn_xy(-o->rot, &a, &b);
    *x = a + o->w / 2;
    *y = b + o->h / 2;
}

static float to_seg(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy,
          t = l > 0 ? clampf(((x - x0) * dx + (y - y0) * dy) / l, 0, 1) : 0;
    return hypotf(x - x0 - t * dx, y - y0 - t * dy);
}

bool obj_has(const struct obj *o, float x, float y, float tol) {
    if (o->kind != OB_LINE) {
        obj_local(o, &x, &y);
        return x >= -tol && y >= -tol && x <= o->w + tol && y <= o->h + tol;
    }
    float p[4], m, b = 1e9f;
    line_ends(o, p);
    m = (p[0] + p[2]) / 2;
    if (o->shape == LN_LINE) b = to_seg(x, y, p[0], p[1], p[2], p[3]);
    else if (o->shape == LN_ELBOW)
        b = MIN(
            MIN(to_seg(x, y, p[0], p[1], m, p[1]), to_seg(x, y, m, p[1], m, p[3])), to_seg(x, y, m, p[3], p[2], p[3]));
    else {
        float lx = p[0], ly = p[1];
        for (int i = 1; i <= 16; i++) {
            float t = i / 16.0f, q = 1 - t, a = q * q * q, e = 3 * q * q * t, g = 3 * q * t * t, h = t * t * t,
                  nx = a * p[0] + (e + g) * m + h * p[2], ny = (a + e) * p[1] + (g + h) * p[3];
            b = MIN(b, to_seg(x, y, lx, ly, nx, ny));
            lx = nx;
            ly = ny;
        }
    }
    return b <= tol + o->lw / 2;
}

struct rect obj_bounds(const struct obj *o) {
    if (!o->rot || o->kind == OB_LINE) return R(o->x, o->y, o->w, o->h);
    float w = o->rot * (float)M_PI / 180, c = fabsf(cosf(w)), s = fabsf(sinf(w));
    return center(R(o->x, o->y, o->w, o->h), o->w * c + o->h * s, o->w * s + o->h * c);
}

static int kin(int role) { return role == RO_SUB ? RO_BODY : role; }  // a subtitle becomes a body and back

static void to_layout(struct deck *d, struct slide *s, int lay) {
    s->lay = lay;
    const struct layout *l = lay_of(d, s);
    bool used[64] = { 0 };
    for (int i = 0; i < s->n; i++) {
        struct obj *o = s->o[i];
        if (!o->role || o->role >= RO_NUM) {
            if (o->t && !o->fill && o->t->ink) o->t->ink = ink_of(d, s);
            continue;
        }
        const struct obj *q = NULL;
        int at = -1;
        for (int pass = 0; pass < 3 && !q; pass++)
            for (int k = 0; k < MIN(l->n, 64); k++) {
                const struct obj *e = l->o[k];
                if (used[k] || !e->role || e->role >= RO_NUM ||
                    (pass == 0          ? e->role != o->role || e->idx != o->idx
                            : pass == 1 ? e->role != o->role
                                        : kin(e->role) != kin(o->role)))
                    continue;
                q = e;
                at = k;
                break;
            }
        if (!q) {
            if (obj_empty(o)) {
                obj_free(o);
                memmove(s->o + i, s->o + i + 1, (--s->n - i) * sizeof(*s->o));
                i--;
            } else o->own = true;
            continue;
        }
        used[at] = true;
        if (o->ref > 1) {
            o->ref--;
            s->o[i] = o = obj_copy(o);
        }
        o->role = q->role;
        o->idx = q->idx;
        if (!o->own) {
            o->x = q->x;
            o->y = q->y;
            obj_size(o, q->w, q->h);
            if (o->pic && q->role == RO_PIC) {
                float a = (float)o->pic->w / o->pic->h, b = o->w / MAX(o->h, 1);
                memset(o->crop, 0, sizeof(o->crop));
                if (a > b) o->crop[0] = o->crop[2] = (1 - b / a) / 2;
                else o->crop[1] = o->crop[3] = (1 - a / b) / 2;
            }
        }
        if (o->kind != OB_TABLE) restyle(o, q);
    }
    for (int k = 0; k < MIN(l->n, 64); k++)
        if (!used[k] && l->o[k]->role && l->o[k]->role < RO_NUM) obj_add(s, from_place(l->o[k]));
}

void slide_layout(struct deck *d, int i, int lay) {
    struct slide *s = own_slide(d, i);
    for (int k = 0; k < s->n; k++)
        if (s->o[k]->ref > 1) {
            s->o[k]->ref--;
            s->o[k] = obj_copy(s->o[k]);
        }
    to_layout(d, s, lay);
}

// ---- designs ------------------------------------------------------------------------------------
color theme_color(const struct design *z, int i) {
    return i == 0 ? z->bg : i == 1 ? z->ink : i == 2 ? z->bg2 : i == 3 ? z->ink2 : z->ac[CLAMP(i - 4, 0, 5)];
}

enum { LK_BAR, LK_CIRCLES, LK_SERIF, LK_LEFT, LK_TOP, LK_WAVE, LK_FRAME, LK_CORNER };

static const struct dz {
    const char *name;
    u32 bg, bg2, ink, ink2, ac[6];
    int look;
    const char *head, *body;
    u32 ta, tb, tink;
} DZ[] = {
    { "Clear", 0xFFFFFF, 0xF1F4F9, 0x1B2436, 0x5B6780, { 0x257DE0, 0xF47230, 0x00B894, 0xF2A600, 0xEE7FAC, 0x6A4CE2 },
        LK_BAR, "Inter", "Inter", 0xFFFFFF, 0, 0x1B2436 },
    { "Aurora", 0x12122B, 0x221E48, 0xF3F2FF, 0xB4B0DA, { 0x9C86FF, 0x2BC4DE, 0xF76FB2, 0xF5B83D, 0x3FCB95, 0xFF7D6B },
        LK_CIRCLES, "Inter", "Inter", 0x17153A, 0x3A1F6B, 0xFFFFFF },
    { "Paper", 0xFBF7F0, 0xF1E9DC, 0x2B2622, 0x7A6E62, { 0xB4532A, 0x2F7F72, 0xD19A2A, 0x5B5BA8, 0x9C3D54, 0x6E7F3A },
        LK_SERIF, "Liberation Serif", "Liberation Serif", 0xF6EEE1, 0, 0x2B2622 },
    { "Slate", 0xF6F7F9, 0xE6E9EF, 0x232936, 0x646E82, { 0x3A6FE0, 0xE8743B, 0x19A979, 0xD9A400, 0xC94F9B, 0x5A6275 },
        LK_LEFT, "Inter", "Inter", 0x232936, 0x34405A, 0xFFFFFF },
    { "Ocean", 0xFFFFFF, 0xE8F2FA, 0x10314F, 0x54718C, { 0x0B6FB8, 0x12A5A0, 0xF08A3C, 0x6C5CC8, 0xE05A6D, 0xE5B52B },
        LK_TOP, "Inter", "Inter", 0x0A3F73, 0x0B7FA8, 0xFFFFFF },
    { "Sunrise", 0xFFFFFF, 0xFFF1EA, 0x33202A, 0x8A6A74, { 0xF2583E, 0xF7A325, 0xB6348A, 0x2A9DB5, 0x6B52C8, 0x4E9F50 },
        LK_WAVE, "Inter", "Inter", 0xF2583E, 0xB6348A, 0xFFFFFF },
    { "Terminal", 0x0C1116, 0x17212B, 0xD7E3EE, 0x8397A9,
        { 0x3FD08A, 0x4FA8FF, 0xF2B544, 0xF2707A, 0xB18CFF, 0x38C4C9 }, LK_FRAME, "JetBrains Mono", "JetBrains Mono",
        0x0C1116, 0, 0x3FD08A },
    { "Forest", 0xF7F9F4, 0xE6EDE0, 0x1D2F26, 0x5F7468, { 0x1F7A4F, 0xE08A2C, 0x3C7FB8, 0xB94E3D, 0x8FA63A, 0x7A5AA8 },
        LK_CORNER, "Inter", "Inter", 0x123C2A, 0x1F6B48, 0xFFFFFF },
};
int ndesigns(void) { return LEN(DZ); }

static struct obj *deco(struct layout *l, int shape, float x, float y, float w, float h, color c) {
    struct obj *o = obj_new(OB_BOX);
    o->shape = shape;
    memcpy(o->adj, SHAPES[shape].a, sizeof(o->adj));
    o->x = x;
    o->y = y;
    o->w = w;
    o->h = h;
    o->fill = c;
    o->lw = 0;
    l->o = realloc(l->o, (l->n + 1) * sizeof(*l->o));
    l->o[l->n++] = o;
    return o;
}

struct design *design_new(int k, float W, float H) {
    const struct dz *q = &DZ[CLAMP(k, 0, LEN(DZ) - 1)];
    struct design *z = calloc(1, sizeof(*z));
    z->ref = 1;
    strcpy(z->name, q->name);
    strcpy(z->head, q->head);
    strcpy(z->body, q->body);
    z->bg = RGB(q->bg);
    z->bg2 = RGB(q->bg2);
    z->ink = RGB(q->ink);
    z->ink2 = RGB(q->ink2);
    for (int i = 0; i < 6; i++) z->ac[i] = RGB(q->ac[i]);
    z->link = z->ac[0];
    z->dark = luma(z->bg) < 0.4f;
    static const struct {
        const char *n, *t;
    } L[] = { { "Title", "title" }, { "Title and text", "obj" }, { "Section", "secHead" }, { "Two columns", "twoObj" },
        { "Text and picture", "picTx" }, { "Title only", "titleOnly" }, { "Statement", "cust" }, { "Blank", "blank" } };
    z->nl = LEN(L);
    z->l = calloc(z->nl, sizeof(*z->l));
    float s = MIN(W / 960, H / 540), ox = (W - 960 * s) / 2, oy = 0;
    (void)oy;
    color a = z->ac[0], b = z->ac[1];
#define X(v) ((v) * W / 960)
#define Y(v) ((v) * H / 540)
#define F(v) ((v) * s)
    for (int i = 0; i < z->nl; i++) {
        struct layout *l = &z->l[i];
        strcpy(l->name, L[i].n);
        strcpy(l->type, L[i].t);
        bool open = i == 0 || i == 2 || i == 6, big = i == 0;
        l->bg = open ? (struct bground){ RGB(q->ta), q->tb ? RGB(q->tb) : 0, 40 } : (struct bground){ z->bg, 0, 0 };
        if (q->look == LK_CIRCLES && !open) l->bg = (struct bground){ z->bg, mix(z->bg, z->bg2, 0.8f), 60 };
        l->ink = open ? RGB(q->tink) : z->ink;
        color dim = open ? mix(l->bg.b ? mix(l->bg.a, l->bg.b, 0.5f) : l->bg.a, l->ink, 0.72f) : z->ink2;
        float left = 56, top = 34, th = 70, by = 124, bh = 366;
        int ta = A_LEFT;
        if (q->look == LK_FRAME && open) dim = z->ink;
        switch (q->look) {
        case LK_BAR:
            if (open) {
                deco(l, SH_RECT, 0, 0, X(14), H, a);
                if (big) deco(l, SH_ROUND, X(82), Y(300), F(72), F(6), b)->adj[0] = 0.5f;
            } else if (i < 7) deco(l, SH_ROUND, X(left + 7), Y(28), F(46), F(5), a)->adj[0] = 0.5f;
            break;
        case LK_CIRCLES:
            if (open) {
                deco(l, SH_ELLIPSE, X(660), Y(-150), F(430), F(430), alpha(a, 0.28f));
                deco(l, SH_ELLIPSE, X(800), Y(250), F(330), F(330), alpha(b, 0.22f));
                deco(l, SH_ELLIPSE, X(-120), Y(400), F(300), F(300), alpha(z->ac[2], 0.2f));
            } else deco(l, SH_ELLIPSE, X(850), Y(-110), F(230), F(230), alpha(a, 0.2f));
            break;
        case LK_SERIF:
            ta = open ? A_CENTER : A_LEFT;
            if (big) {
                deco(l, SH_RECT, X(430), Y(286), X(100), Y(1.5f), a);
                struct obj *f = deco(l, SH_RECT, X(26), Y(26), W - X(52), H - Y(52), 0);
                f->line = alpha(a, 0.5f);
                f->lw = 1;
            } else if (!open && i < 7)
                deco(
                    l, SH_RECT, X(left + 7), Y(106), i == 4 ? X(440) : W - X(2 * left + 14), Y(1), alpha(z->ink, 0.3f));
            break;
        case LK_LEFT:
            left = open ? 56 : 72;
            if (!open) {
                deco(l, SH_RECT, 0, 0, X(30), H, z->ink);
                deco(l, SH_RECT, X(30), 0, X(5), H, a);
            } else {
                deco(l, SH_PARA, X(700), 0, X(340), H, alpha(a, 0.35f))->adj[0] = 0.4f;
                deco(l, SH_PARA, X(620), 0, X(110), H, alpha(b, 0.5f))->adj[0] = 1.2f;
            }
            break;
        case LK_TOP:
            if (!open && i < 7) {
                deco(l, SH_RECT, 0, 0, W, Y(92), RGB(q->ta));
                deco(l, SH_RECT, 0, Y(92), W, Y(4), b);
                top = 14;
                by = 128;
                bh = 362;
            } else if (open) deco(l, SH_WAVE, X(-20), Y(430), W + X(40), Y(200), alpha(b, 0.45f))->adj[0] = 0.18f;
            break;
        case LK_WAVE:
            if (open) {
                deco(l, SH_WAVE, X(-20), Y(400), W + X(40), Y(260), alpha(b, 0.55f))->adj[0] = 0.2f;
                deco(l, SH_WAVE, X(-20), Y(450), W + X(40), Y(200), alpha(RGB(0xFFFFFF), 0.18f))->adj[0] = 0.16f;
            } else {
                struct obj *w = deco(l, SH_WAVE, X(-20), Y(508), W + X(40), Y(80), a);
                w->adj[0] = 0.2f;
                w->fill2 = z->ac[2];
            }
            break;
        case LK_FRAME: {
            struct obj *f = deco(l, SH_RECT, X(18), Y(18), W - X(36), H - Y(36), 0);
            f->line = alpha(a, open ? 0.8f : 0.35f);
            f->lw = 1;
            for (int c = 0; c < 3; c++)
                deco(l, SH_ELLIPSE, X(32) + F(16) * c, Y(30), F(8), F(8), z->ac[c == 0 ? 3 : c == 1 ? 2 : 0]);
            top = 44;
            by = 130;
            bh = 350;
            break;
        }
        case LK_CORNER:
            if (open) {
                deco(l, SH_RTRI, W - X(420), H - Y(330), X(420), Y(330), alpha(z->ac[4], 0.4f))->mx = true;
                deco(l, SH_RTRI, W - X(260), H - Y(210), X(260), Y(210), alpha(b, 0.75f))->mx = true;
            } else {
                deco(l, SH_RTRI, W - X(90), H - Y(70), X(90), Y(70), a)->mx = true;
                if (i < 7) deco(l, SH_RECT, X(left - 14), Y(46), X(5), Y(46), b);
            }
            break;
        }
        color tc = q->look == LK_TOP && !open ? RGB(0xFFFFFF) : q->look == LK_FRAME && !open ? a : 0;
        (void)ox;
#define PUT(role, idx, x, y, w, h, size, va, al, col) \
    place(l, role, idx, X(x), Y(y), X(w), Y(h), F(size), va, al, col, z)
        if (big) {
            PUT(RO_TITLE, 0, 76, 130, ta ? 808 : 780, 150, 52, VA_B, ta, 0);
            PUT(RO_SUB, 1, 76, ta ? 304 : 318, ta ? 808 : 720, 84, 24, VA_T, ta, dim);
        }
        if (i == 2) {
            PUT(RO_TITLE, 0, 76, 170, ta ? 808 : 780, 120, 42, VA_B, ta, 0);
            PUT(RO_SUB, 1, 76, 302, ta ? 808 : 720, 90, 22, VA_T, ta, dim);
        }
        if (i == 6) PUT(RO_TITLE, 0, 110, 110, 740, 300, 40, VA_M, A_CENTER, 0);
        if (i == 1 || i == 3 || i == 5) PUT(RO_TITLE, 0, left, top, 960 - left - 56, th, 34, VA_M, A_LEFT, tc);
        if (i == 1) PUT(RO_BODY, 1, left, by, 960 - left - 56, bh, 24, VA_T, A_LEFT, 0);
        if (i == 3) {
            float w = (960 - left - 56 - 28) / 2;
            PUT(RO_BODY, 1, left, by, w, bh, 22, VA_T, A_LEFT, 0);
            PUT(RO_BODY, 2, left + w + 28, by, w, bh, 22, VA_T, A_LEFT, 0);
        }
        if (i == 4) {
            PUT(RO_PIC, 2, 520,
                q->look == LK_TOP         ? 96
                    : q->look == LK_FRAME ? 19
                                          : 0,
                q->look == LK_FRAME ? 421 : 440,
                q->look == LK_TOP         ? 444
                    : q->look == LK_FRAME ? 502
                                          : 540,
                16, VA_M, A_CENTER, z->ink2);
            PUT(RO_TITLE, 0, left, top, q->look == LK_TOP ? 848 : 440 - (left - 56), q->look == LK_TOP ? th : th + 30,
                q->look == LK_TOP ? 34 : 30, VA_M, A_LEFT, tc);
            PUT(RO_BODY, 1, left, by + (q->look == LK_TOP ? 0 : 30), 440 - (left - 56), bh - 30, 20, VA_T, A_LEFT, 0);
        }
        if (i != 7) {
            bool w = q->look == LK_WAVE && !open;
            PUT(RO_FOOT, 20, left, w ? 482 : 498, 520, 24, 11, VA_M, A_LEFT, dim);
            if (!big) PUT(RO_NUM, 21, q->look == LK_CORNER ? 780 : 844, w ? 482 : 498, 60, 24, 11, VA_M, A_RIGHT, dim);
        }
    }
#undef X
#undef Y
#undef F
#undef PUT
    return z;
}

// the same place in the other palette, also for lighter and darker ones
static color recolor(color c, const struct design *a, const struct design *b) {
    if (!c) return c;
    static const float V[] = { 0, 0.8f, 0.6f, 0.4f, -0.25f, -0.5f };
    for (int i = 0; i < 10; i++)
        for (int k = 0; k < LEN(V); k++) {
            color x = theme_color(a, i), y = theme_color(b, i);
            if (V[k]) {
                x = mix(x, V[k] > 0 ? RGB(0xFFFFFF) : RGB(0), fabsf(V[k]));
                y = mix(y, V[k] > 0 ? RGB(0xFFFFFF) : RGB(0), fabsf(V[k]));
            }
            if ((x & 0xFFFFFF) == (c & 0xFFFFFF)) return (c & 0xFF000000) | (y & 0xFFFFFF);
        }
    return c;
}

void chart_look(struct chart *k, const struct design *z) {
    for (int i = 0; i < 6; i++) k->own[i] = z->ac[i];
    k->own[6] = mix(z->ac[0], z->dark ? RGB(0xFFFFFF) : RGB(0), 0.4f);
    k->own[7] = mix(z->ac[1], z->dark ? RGB(0xFFFFFF) : RGB(0), 0.4f);
}

// to another size of the slide; pictures and round things keep their form
static void obj_scale(struct obj *o, float qx, float qy) {
    float q = MIN(qx, qy), cx = (o->x + o->w / 2) * qx, cy = (o->y + o->h / 2) * qy;
    bool firm = o->kind == OB_PIC || (o->kind == OB_BOX && !o->role && fabsf(o->w - o->h) < 0.5f);
    float w = o->w * (firm ? q : qx), h = o->h * (firm ? q : qy);
    if (o->kind == OB_LINE) {
        o->w = w;
        o->h = h;
    } else obj_size(o, w, h);
    o->x = cx - o->w / 2;
    o->y = cy - o->h / 2;
}

void deck_resize(struct deck *d, float w, float h) {
    float qx = w / d->w, qy = h / d->h;
    struct design *a = d->dz, *z = malloc(sizeof(*z));
    *z = *a;
    z->ref = 1;
    z->l = malloc(MAX(1, a->nl) * sizeof(*z->l));
    for (int i = 0; i < a->nl; i++) {
        struct layout *l = &z->l[i];
        *l = a->l[i];
        if (l->bg.pic) l->bg.pic->ref++;
        l->o = malloc(MAX(1, l->n) * sizeof(*l->o));
        for (int k = 0; k < l->n; k++) {
            l->o[k] = obj_copy(a->l[i].o[k]);
            obj_scale(l->o[k], qx, qy);
        }
    }
    for (int i = 0; i < d->ns; i++)
        for (int k = 0, n = own_slide(d, i)->n; k < n; k++) obj_scale(own_obj(d, i, k), qx, qy);
    d->dz = z;
    design_free(a);
    d->w = w;
    d->h = h;
    d->rev++;
}

void deck_design(struct deck *d, struct design *z) {
    struct design *a = d->dz;
    int *to = malloc(a->nl * sizeof(*to));
    for (int i = 0; i < a->nl; i++) {
        to[i] = MIN(5, z->nl - 1);
        for (int k = 0; k < z->nl; k++)
            if (!strcmp(a->l[i].type, z->l[k].type)) to[i] = k;
        for (int k = 0; k < z->nl; k++)
            if (!strcasecmp(a->l[i].name, z->l[k].name)) to[i] = k;
    }
    for (int i = 0; i < d->ns; i++) {
        struct slide *s = own_slide(d, i);
        int was = CLAMP(s->lay, 0, a->nl - 1);
        color ink = ink_of(d, s);
        if (s->own_bg && !s->bg.pic) {
            s->bg.a = recolor(s->bg.a, a, z);
            s->bg.b = recolor(s->bg.b, a, z);
        }
        for (int k = 0; k < s->n; k++) {
            struct obj *o = own_obj(d, i, k);
            o->fill = recolor(o->fill, a, z);
            o->fill2 = recolor(o->fill2, a, z);
            o->line = recolor(o->line, a, z);
            if (o->ch) {
                bool same = true;
                for (int c = 0; c < 6; c++) same &= o->ch->own[c] == a->ac[c];
                if (same) chart_look(o->ch, z);
                o->ch->ink = recolor(o->ch->ink, a, z);
            }
            struct rdoc *t = o->t;
            if (!t) continue;
            for (int f = 0; f < t->nfont; f++)
                if (!strcasecmp(t->font[f], a->head) && o->role == RO_TITLE) {
                    int n = rd_font(t, z->head);
                    for (int p = 0; p < t->np; p++)
                        for (int r = 0; r < t->p[p]->nr; r++)
                            if (t->p[p]->r[r].a.font == f) t->p[p]->r[r].a.font = n;
                    if (t->st[0].c.font == f) t->st[0].c.font = n;
                    break;
                } else if (!strcasecmp(t->font[f], a->body) && o->role != RO_TITLE) {
                    int n = rd_font(t, z->body);
                    for (int p = 0; p < t->np; p++)
                        for (int r = 0; r < t->p[p]->nr; r++)
                            if (t->p[p]->r[r].a.font == f) t->p[p]->r[r].a.font = n;
                    if (t->st[0].c.font == f) t->st[0].c.font = n;
                    break;
                }
            for (int p = 0; p < t->np; p++) {
                struct para *q = t->p[p];
                q->lw = 0;
                q->a.shade = recolor(q->a.shade, a, z);
                for (int r = 0; r < q->nr; r++) {
                    q->r[r].a.col = recolor(q->r[r].a.col, a, z);
                    q->r[r].a.hi = recolor(q->r[r].a.hi, a, z);
                }
            }
            t->st[0].c.col = recolor(t->st[0].c.col, a, z);
            t->mark = recolor(t->mark, a, z);
            t->lcol = z->link;
            t->ink = o->fill && t->ink != ink ? recolor(t->ink, a, z) : t->ink;
            t->stale = true;
            t->rev++;
        }
        d->dz = z;
        color now = lay_of(d, &(struct slide){ .lay = to[was] })->ink;
        for (int k = 0; k < s->n; k++)
            if (s->o[k]->t && !s->o[k]->role && s->o[k]->t->ink == ink) s->o[k]->t->ink = now;
        to_layout(d, s, to[was]);
        d->dz = a;
    }
    free(to);
    d->dz = z;
    design_free(a);
}

struct deck *deck_new(int k) {
    struct deck *d = calloc(1, sizeof(*d));
    d->w = 960;
    d->h = 540;
    d->dz = design_new(k, d->w, d->h);
    slide_put(d, 0, slide_new(d, 0));
    deck_ready(d);
    return d;
}

// ---- tables and charts --------------------------------------------------------------------------
void obj_table(struct deck *d, struct slide *s, struct obj *o, int rows, int cols) {
    rd_free(o->t);
    struct rdoc *t = o->t = box_text(d->dz->body, 16, 0, 0, A_LEFT, 0, 1.1f);
    t->ink = ink_of(d, s);
    t->lcol = d->dz->link;
    t->only_table = true;
    o->kind = OB_TABLE;
    o->ml = o->mr = o->mt = o->mb = 0;
    rp_free(t->p[0]);
    t->np = 0;
    struct rtable *g = rd_table(t, 0);
    g->ncol = cols;
    g->pad = 6;
    g->minh = o->h > 0 ? o->h / rows : 34;
    g->lines = false;
    for (int i = 0; i < cols; i++) g->w[i] = o->w / cols;
    color a = d->dz->ac[0], paper = paper_of(d, s);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            struct para *p = rp_new(t, 0);
            p->a.tbl = g->id;
            p->a.row = r;
            p->a.col = c;
            p->a.span = 1;
            if (!r) {
                p->a.head = 1;
                p->a.shade = a;
                p->r[0].a.fl |= C_BOLD;
                p->r[0].a.col = on_color(a);
            } else p->a.shade = mix(paper, a, r & 1 ? 0.07f : 0.15f);
            rd_push(t, p);
        }
    rd_ready(t);
    t->pw = o->w;
    rd_layout(t);
    o->h = t->height;
}

void obj_chart(struct deck *d, struct obj *o, int kind) {
    if (!o->bk) {
        o->bk = bk_new();
        static const char *const T[5][3] = { { "", "2025", "2026" }, { "Spring", "24", "31" }, { "Summer", "42", "48" },
            { "Autumn", "35", "44" }, { "Winter", "28", "39" } };
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 3; c++)
                if (*T[r][c]) cell_type(o->bk, 0, r, c, r ? T[r][c] : sfmt("'%s", T[r][c]));
        bk_ready(o->bk);
    }
    if (!o->ch) {
        o->ch = calloc(1, sizeof(*o->ch));
        o->ch->ref = 1;
        o->ch->head_row = o->ch->head_col = o->ch->legend = true;
        o->ch->data = (struct area){ 0, 0, 4, 2 };
        chart_look(o->ch, d->dz);
    }
    o->ch->kind = kind;
    o->kind = OB_CHART;
}

// ---- drawing ------------------------------------------------------------------------------------
struct tplace text_place(struct obj *o) {
    struct rdoc *t = o->t;
    struct rect r = o->kind == OB_BOX ? shape_inner(o) : R(0, 0, o->w, o->h);
    if (o->mx != o->my) r.x = o->w - r.x - r.w;  // upside down is turned and mirrored
    r.x += o->ml;
    r.y += o->mt;
    r.w = MAX(r.w - o->ml - o->mr, 4);
    r.h = MAX(r.h - o->mt - o->mb, 1);
    float q = 1, dx = 0;
    if (o->kind == OB_TABLE) {
        if (t->pw != o->w) {
            t->pw = o->w;
            t->stale = true;
        }
        rd_layout(t);
        return (struct tplace){ 0, 0, 1 };
    }
    if (o->fit == FIT_SHRINK && o->fw == o->w && o->fh == o->h && o->frev == t->rev + 1) q = o->scale;
    else if (o->fit == FIT_SHRINK) {
        static const float S[] = { 1, 0.92f, 0.85f, 0.78f, 0.7f, 0.62f, 0.55f, 0.48f, 0.42f, 0.36f, 0.3f, 0.25f };
        for (int i = 0; i < LEN(S); i++) {
            q = S[i];
            float w = r.w / q;
            if (t->pw != w) {
                t->pw = w;
                t->stale = true;
            }
            rd_layout(t);
            if (t->height * q <= r.h + 0.5f) break;
        }
        o->scale = q;
        o->fw = o->w;
        o->fh = o->h;
        o->frev = t->rev + 1;
    }
    float w = r.w / q;
    if (o->nowrap) {
        float big = 0;
        t->pw = 20000;
        t->stale = true;
        rd_layout(t);
        for (int i = 0; i < t->np; i++) {
            struct para *p = t->p[i];
            for (int k = 0; k < p->nl; k++)
                big = MAX(big,
                    p->l[k].w + p->a.left + p->a.right + (p->a.list ? t->step * (p->a.level + 1) : 0) +
                        (k ? 0 : MAX(0, p->a.list ? p->wide : p->a.first)));
        }
        w = MAX(big + 1, 4);
        int al = t->p[0]->a.align;
        dx = al == A_CENTER ? (r.w - w) / 2 : al == A_RIGHT ? r.w - w : 0;
    }
    if (t->pw != w) {
        t->pw = w;
        t->stale = true;
    }
    rd_layout(t);
    float h = t->height * q;
    return (struct tplace){ r.x + dx, r.y + (o->va == VA_M ? (r.h - h) / 2 : o->va == VA_B ? r.h - h : 0), q };
}

void obj_grow(struct obj *o, float least) {
    if (o->fit != FIT_GROW || o->kind != OB_BOX || !o->t) return;
    struct rect q = shape_inner(o);
    text_place(o);
    float need = MAX(MAX(o->t->height, least) + o->mt + o->mb, 8), h = q.h > 1 ? o->h * need / q.h : need, w = o->w;
    if (o->nowrap) need = o->t->pw + o->ml + o->mr, w = q.w > 1 ? o->w * need / q.w : need;
    // the edge where the text starts stays where it is, also of a turned box
    int al = o->t->p[0]->a.align;
    float kx = (al == A_CENTER         ? 0
                       : al == A_RIGHT ? o->w - w
                                       : w - o->w) /
        2,
          ky = (o->va == VA_M          ? 0
                       : o->va == VA_B ? o->h - h
                                       : h - o->h) /
        2;
    turn_xy(o->rot, &kx, &ky);
    o->x += (o->w - w) / 2 + kx;
    o->y += (o->h - h) / 2 + ky;
    o->w = w;
    o->h = h;
}

static void grad_of(struct rect r, float deg, float *g) {
    float a = deg * (float)M_PI / 180, c = cosf(a), s = sinf(a), l = (fabsf(r.w * c) + fabsf(r.h * s)) / 2,
          x = r.x + r.w / 2, y = r.y + r.h / 2;
    g[0] = x - c * l;
    g[1] = y - s * l;
    g[2] = x + c * l;
    g[3] = y + s * l;
}

void bg_draw(struct canvas *c, struct bground g, struct rect r) {
    if (g.pic) {
        float a = (float)g.pic->w / g.pic->h, b = r.w / r.h;
        struct box o = clip_to(c, r);
        float w = a > b ? r.h * a : r.w, h = a > b ? r.h : r.w / a;
        pm_draw(c, g.pic->data, g.pic->n, center(r, w, h), NULL, 1);
        c->clip = o;
        return;
    }
    if (!g.b) {
        fill(c, r, g.a ? g.a : RGB(0xFFFFFF));
        return;
    }
    float q[4];
    grad_of(r, g.dir, q);
    p_begin(c);
    shape_path(SH_RECT, r, SHAPES[0].a, NULL);
    p_fill_grad(g.a, g.b, q[0], q[1], q[2], q[3]);
}

static struct image *cut_of(void *arg) {  // the part of the picture that is shown, with round corners or as an ellipse
    const struct obj *o = arg;
    float cw = MAX(1 - o->crop[0] - o->crop[2], .02f), ch = MAX(1 - o->crop[1] - o->crop[3], .02f);
    struct image *m = pm_image(o->pic->data, o->pic->n, o->w * 2 / cw, o->h * 2 / ch);
    int x0 = clampf(o->crop[0], 0, 0.98f) * m->w, y0 = clampf(o->crop[1], 0, 0.98f) * m->h,
        x1 = m->w - (int)(clampf(o->crop[2], 0, 0.98f) * m->w), y1 = m->h - (int)(clampf(o->crop[3], 0, 0.98f) * m->h);
    x1 = MIN(MAX(x1, x0 + 1), m->w);
    y1 = MIN(MAX(y1, y0 + 1), m->h);
    struct image *n = image_new(x1 - x0, y1 - y0);
    if (!n) return NULL;
    for (int y = 0; y < n->h; y++) memcpy(n->px + (size_t)y * n->w, m->px + (size_t)(y + y0) * m->w + x0, n->w * 4);
    float w = MAX(o->w, 1), h = MAX(o->h, 1), rr = o->shape == SH_ROUND ? clampf(o->adj[0], 0, 0.5f) * MIN(w, h) : 0,
          px = n->w / w;
    for (int y = 0; y < n->h; y++)
        for (int x = 0; x < n->w; x++) {
            float u = (x + 0.5f) * w / n->w, v = (y + 0.5f) * h / n->h, a;
            if (o->shape == SH_ELLIPSE) {
                float ex = (u - w / 2) / (w / 2), ey = (v - h / 2) / (h / 2), l = sqrtf(ex * ex + ey * ey);
                a = (1 - l) * MIN(w, h) / 2 * px + 0.5f;
            } else {
                float dx = u - clampf(u, rr, w - rr), dy = v - clampf(v, rr, h - rr);
                a = dx || dy ? (rr - sqrtf(dx * dx + dy * dy)) * px + 0.5f : 1;
            }
            if (a < 1) {
                u32 *p = &n->px[(size_t)y * n->w + x];
                *p = scale8(*p, clampf(a, 0, 1) * 255);
            }
        }
    return n;
}

static void pic_draw(struct canvas *c, struct obj *o, struct rect r) {
    if (o->shape != SH_ROUND && o->shape != SH_ELLIPSE) {
        pm_draw(c, o->pic->data, o->pic->n, r, o->crop, o->op);
        return;
    }
    float v[8] = { o->crop[0], o->crop[1], o->crop[2], o->crop[3], o->adj[0], o->shape, o->w, o->h };
    u64 f = 14695981039346656037ull;
    for (int i = 0; i < 8; i++) f = (f ^ (u64)lrintf(v[i] * 4096)) * 1099511628211ull;
    struct image *m = pm_form(o->pic->data, f | 1, cut_of, o);
    if (m) draw_image(c, m, r, 0, o->op);
}

static bool is_open(const struct obj *o) { return o->shape == SH_ARC; }

static void dashes(const struct obj *o, float z) {
    float w = MAX(o->lw, 0.75f) * z;
    if (o->dash == DA_DASH) p_dash(w * 4, w * 3);
    else if (o->dash == DA_DOT) p_dash(w * 0.4f, w * 2.2f);
    else if (o->dash == DA_DASHDOT) p_dashes((float[]){ w * 4, w * 3, w * 0.4f, w * 3 }, 4);
}

static void arrow(struct canvas *c, int kind, float x, float y, float dx, float dy, float s, float w, color col) {
    float l = hypotf(dx, dy);
    if (!kind || l < 1e-3f) return;
    dx /= l;
    dy /= l;
    p_begin(c);
    if (kind == AH_DOT) {
        p_move(x + s * 0.5f, y);
        p_arc(x, y, s * 0.5f, s * 0.5f, 0, 2 * (float)M_PI);
        p_fill(col);
        return;
    }
    if (kind == AH_DIAMOND) {
        float q = s * 0.6f;
        p_move(x + dx * q, y + dy * q);
        p_line(x - dy * q, y + dx * q);
        p_line(x - dx * q, y - dy * q);
        p_line(x + dy * q, y - dx * q);
        p_close();
        p_fill(col);
        return;
    }
    float bx = x - dx * s, by = y - dy * s, h = s * 0.5f;
    if (kind == AH_ARROW) {
        p_move(x, y);
        p_line(bx - dy * h, by + dx * h);
        p_line(bx + dy * h, by - dx * h);
        p_close();
        p_fill(col);
    } else {
        p_move(bx - dy * h, by + dx * h);
        p_line(x, y);
        p_line(bx + dy * h, by - dx * h);
        p_stroke(w, col);
    }
}

static void line_draw(struct canvas *c, struct obj *o, float x, float y, float z) {
    float p[4];
    line_ends(o, p);
    float x0 = x + p[0] * z, y0 = y + p[1] * z, x1 = x + p[2] * z, y1 = y + p[3] * z, w = MAX(o->lw, 0.25f) * z,
          s = MAX(o->lw * 3.6f, 7) * z, ax = x1 - x0, ay = y1 - y0, bx = ax, by = ay, l = hypotf(ax, ay),
          mx = (x0 + x1) / 2;
    if (o->shape != LN_LINE) {
        ax = bx = x1 >= x0 ? 1 : -1;
        ay = by = 0;
        l = 1;
    }
    if (l < 1e-3f) return;
    float u0 = o->head == AH_ARROW ? s * 0.8f : 0, u1 = o->tail == AH_ARROW ? s * 0.8f : 0, fx0 = x0 + ax / l * u0,
          fy0 = y0 + ay / l * u0, fx1 = x1 - bx / l * u1, fy1 = y1 - by / l * u1;
    p_begin(c);
    p_move(fx0, fy0);
    if (o->shape == LN_ELBOW) {
        p_line(mx, y0);
        p_line(mx, y1);
    }
    if (o->shape == LN_CURVE) p_cubic(mx, y0, mx, y1, fx1, fy1);
    else p_line(fx1, fy1);
    dashes(o, z);
    p_stroke(w, o->line);
    arrow(c, o->head, x0, y0, -ax, -ay, s, w, o->line);
    arrow(c, o->tail, x1, y1, bx, by, s, w, o->line);
}

static void extras(struct canvas *c, struct obj *o, struct rect r, float z) {  // lines and shades inside a shape
    float ss = MIN(r.w, r.h), q = clampf(o->adj[0], 0, 0.5f) * ss;
    if (o->shape == SH_CAN) {
        q = clampf(o->adj[0], 0, 0.5f * r.h / ss) * ss / 2;
        p_begin(c);
        p_move(r.x + r.w, r.y + q);
        p_arc(r.x + r.w / 2, r.y + q, r.w / 2, q, 0, 2 * (float)M_PI);
        if (o->fill) p_fill(alpha(RGB(0xFFFFFF), 0.25f));
        if (o->line) p_stroke(o->lw * z, o->line);
    }
    if (o->shape == SH_CUBE) {
        q = clampf(o->adj[0], 0, 1) * ss;
        float x1 = r.x + r.w, y1 = r.y + r.h;
        if (o->fill) {
            p_begin(c);
            p_move(r.x, r.y + q);
            p_line(r.x + q, r.y);
            p_line(x1, r.y);
            p_line(x1 - q, r.y + q);
            p_close();
            p_fill(alpha(RGB(0xFFFFFF), 0.25f));
            p_begin(c);
            p_move(x1 - q, r.y + q);
            p_line(x1, r.y);
            p_line(x1, y1 - q);
            p_line(x1 - q, y1);
            p_close();
            p_fill(alpha(RGB(0), 0.22f));
        }
        if (o->line) {
            p_begin(c);
            p_move(r.x, r.y + q);
            p_line(x1 - q, r.y + q);
            p_line(x1, r.y);
            p_move(x1 - q, r.y + q);
            p_line(x1 - q, y1);
            p_stroke(o->lw * z, o->line);
        }
    }
    if (o->shape == SH_FOLD) {
        p_begin(c);
        p_move(r.x + r.w - q, r.y + r.h);
        p_line(r.x + r.w - q * 0.8f, r.y + r.h - q * 0.8f);
        p_line(r.x + r.w, r.y + r.h - q);
        p_close();
        if (o->fill) p_fill(alpha(RGB(0), 0.2f));
        if (o->line) p_stroke(o->lw * z, o->line);
    }
}

static void soft_shadow(struct canvas *c, struct obj *o, struct rect r, float z) {
    float a = (o->fill ? (o->fill >> 24) / 255.0f : 1) / 3, big = MAX(r.w, r.h), room = 24 * z;
    if (is_open(o) || (!o->fill && !o->pic) || !(big < 4000 * z) || (c->sink && !c->sink->placed)) return;
    if ((o->shape == SH_RECT || o->shape == SH_ROUND) && !o->rot && !c->sink) {
        shadow(c, r, o->shape == SH_ROUND ? clampf(o->adj[0], 0, 0.5f) * MIN(r.w, r.h) : 0, 12 * z, 4 * z,
            alpha(0xFF000000, a));
        return;
    }
    // the shape in a small picture that loses its edges
    double t = o->rot * M_PI / 180, w = fabs(r.w * cos(t)) + fabs(r.h * sin(t)),
           h = fabs(r.w * sin(t)) + fabs(r.h * cos(t));
    float s = (c->sink ? 0.86f : 0.47f) / z;
    struct rect q = R(r.x + r.w / 2 - w / 2 - room, r.y + r.h / 2 - h / 2 - room, w + 2 * room, h + 2 * room);
    struct image *p = image_new(ceilf(q.w * s), ceilf(q.h * s));
    if (!p) return;
    struct canvas k = image_canvas(p, s), e;
    struct rect u = R(r.x - q.x, r.y - q.y + 4 * z, r.w, r.h);
    struct turn turn;
    e = turned(&k, &turn, u, o->rot, o->mx, o->my);
    p_begin(&e);
    shape_path(o->shape, u, o->adj, o->path);
    if (o->shape == SH_FRAME || o->shape == SH_PATH) p_fill_eo(RGB(0));
    else p_fill(RGB(0));
    image_blur(p, c->sink ? 9 : 4);
    draw_image(c, p, R(q.x, q.y, p->w / s, p->h / s), 0, a);
    image_free(p);
}

static void prompt(struct canvas *c, struct obj *o, struct rect r, float z) {  // an empty place
    static const char *const N[] = { "", "Title", "Subtitle", "Text", "Picture" };
    color ink = o->t && o->t->st[0].c.col ? o->t->st[0].c.col : o->t && o->t->ink ? o->t->ink : RGB(0x14171F);
    p_begin(c);
    shape_path(SH_RECT, inset(r, 0.5f), SHAPES[0].a, NULL);
    p_dash(4, 3);
    p_stroke(1, alpha(ink, 0.35f));
    if (o->role == RO_PIC) {
        fill(c, r, alpha(ink, 0.08f));
        float s = MIN(MIN(r.w, r.h) * 0.3f, 48 * z);
        icon(c, "image", center(R(r.x, r.y - 14 * z, r.w, r.h), s, s), alpha(ink, 0.55f));
        if (r.h > 90 * z)
            text_in(c, R(r.x, r.y + r.h / 2 + s / 2 - 4 * z, r.w, 24 * z), A_CENTER, F_REG, 15 * z,
                "Click for a picture", alpha(ink, 0.6f));
        return;
    }
    struct rstyle *s = &o->t->st[0];
    float fs = box_size(o->t, 0) / 2.0f, lh = line_h(rd_face(o->t, &s->c), fs),
          x = o->ml + (s->p.list ? o->t->step : 0),
          y = o->va == VA_M ? (o->h - lh) / 2
        : o->va == VA_B     ? o->h - o->mb - lh
                            : o->mt;
    const char *t = N[CLAMP(o->role, 0, 4)];
    int f = rd_face(o->t, &s->c);
    float w = text_w(f, fs, t);
    if (s->p.align == A_CENTER) x = (o->w - w) / 2;
    else if (s->p.align == A_RIGHT) x = o->w - o->mr - w;
    if (s->p.list)
        disc(c, r.x + (x - o->t->step + fs * 0.3f) * z, r.y + (y + lh * 0.56f) * z, fs * 0.13f * z, alpha(ink, 0.45f));
    text(c, f, fs * z, r.x + x * z, r.y + y * z, t, alpha(ink, 0.45f));
}

void obj_draw(struct canvas *c, struct deck *d, struct slide *s, struct obj *o, float x, float y, float z, int fl) {
    if (o->kind == OB_LINE) {
        line_draw(c, o, x, y, z);
        return;
    }
    struct rect r = R(x + o->x * z, y + o->y * z, o->w * z, o->h * z);
    if (!isfinite(r.x + r.y + r.w + r.h) || r.w > 1e5f || r.h > 1e5f) return;
    if (obj_empty(o)) {
        if (fl & DW_EDIT && o->role < RO_NUM) prompt(c, o, r, z);
        if (!o->fill && !o->line) return;
    }
    struct turn t;
    struct canvas k, *q = c;
    bool odd = o->rot || o->mx || o->my;
    if (odd) {
        k = turned(c, &t, r, o->rot, o->mx, o->my);
        q = &k;
    }
    if (o->shadow) soft_shadow(c, o, r, z);
    if (o->kind == OB_BOX && (o->fill || (o->line && o->lw > 0))) {
        bool plain = o->shape == SH_RECT && !odd;
        if (o->fill) {
            int sh = is_open(o) ? SH_PIE : o->shape;
            if (o->fill2) {
                float g[4];
                grad_of(r, o->gdir, g);
                p_begin(q);
                shape_path(sh, r, o->adj, o->path);
                p_fill_grad_eo(o->fill, o->fill2, g[0], g[1], g[2], g[3]);
            } else if (plain) fill(q, r, o->fill);
            else {
                p_begin(q);
                shape_path(sh, r, o->adj, o->path);
                if (o->shape == SH_FRAME || o->shape == SH_PATH) p_fill_eo(o->fill);
                else p_fill(o->fill);
            }
        }
        if (o->line && o->lw > 0) {
            p_begin(q);
            shape_path(o->shape, r, o->adj, o->path);
            dashes(o, z);
            p_stroke(o->lw * z, o->line);
        }
        extras(q, o, r, z);
    }
    if (o->pic) {
        pic_draw(q, o, r);
        if (o->kind == OB_PIC || o->role == RO_PIC)
            if (o->line && o->lw > 0) {
                p_begin(q);
                shape_path(o->shape == SH_ELLIPSE || o->shape == SH_ROUND ? o->shape : SH_RECT, r, o->adj, NULL);
                dashes(o, z);
                p_stroke(o->lw * z, o->line);
            }
    }
    if (o->kind == OB_CHART && o->ch)
        chart_draw_on(q, o->bk, o->ch, r, z * 1.62f, paper_of(d, s), o->ch->ink ? o->ch->ink : ink_of(d, s));
    if (o->t && (o->kind == OB_BOX || o->kind == OB_TABLE) && !(o->t->np == 1 && !o->t->p[0]->n && !(fl & DW_MARKS))) {
        struct tplace p = text_place(o);
        struct turn tt;
        struct canvas kt, *w = c;
        if (o->rot || o->my) {
            kt = turned(c, &tt, r, o->rot + (o->my ? 180 : 0), false, false);
            w = &kt;
        }
        rd_draw(w, o->t, r.x + p.x * z, r.y + p.y * z, z * p.z, -1e6f, 1e6f, fl & DW_MARKS);
    }
}

static void field(struct canvas *c, const struct layout *l, int role, const char *t, float x, float y, float z) {
    for (int i = 0; i < l->n; i++) {
        const struct obj *o = l->o[i];
        if (o->role != role || !o->t) continue;
        struct cattr a = o->t->st[0].c;
        text_in(c, R(x + (o->x + o->ml) * z, y + o->y * z, (o->w - o->ml - o->mr) * z, o->h * z), o->t->st[0].p.align,
            rd_face(o->t, &a), a.size / 2.0f * z, t, a.col ? a.col : l->ink);
    }
}

void slide_draw(
    struct canvas *c, struct deck *d, struct slide *s, float x, float y, float z, int fl, const struct obj *marked) {
    struct rect r = R(x, y, d->w * z, d->h * z);
    struct box o = clip_to(c, r);
    bg_draw(c, bg_of(d, s), r);
    const struct layout *l = lay_of(d, s);
    for (int i = 0; i < l->n; i++)
        if (!l->o[i]->role) obj_draw(c, d, s, l->o[i], x, y, z, 0);
    for (int i = 0; i < s->n; i++)
        obj_draw(c, d, s, s->o[i], x, y, z, (fl & DW_EDIT) | (s->o[i] == marked ? DW_MARKS : 0));
    if (strcmp(l->type, "title")) {
        if (d->numbers) {
            int n = 0;
            while (n < d->ns && d->s[n] != s) n++;
            field(c, l, RO_NUM, sfmt("%d", n < d->ns ? n + 1 : 1), x, y, z);
        }
        if (*d->foot) field(c, l, RO_FOOT, d->foot, x, y, z);
    }
    c->clip = o;
}

int deck_pdf(struct deck *d, const char *path);

// ---- templates ----------------------------------------------------------------------------------
// One line, one thing: "=5" a slide with that layout, "T:" title, "S:" subtitle, "* " and "** " list entries, ". " a
// plain paragraph, "|" the next text, "N:" notes, "O shape x y w h colour size|text" a shape, "C kind x y w
// h|title;names;series: numbers;…" a chart, "G x y w h|a,b;c,d" a table, "L x y x y colour" a line with an arrow.
static const struct tmpl {
    const char *name;
    int design;
    const char *text;
} TMPL[] = {
    { "Blank", 0, "=0\n" },
    { "Pitch", 1,
        "=0\nT:Name of your idea\nS:One sentence that says what it does and for whom\n=1\nT:The problem\n* Who has it, and how often\n* What it costs them today\n* Why nobody has solved it well\nN:Tell a short story about one person who has this problem.\n=3\nT:Our answer\n* What it does\n* Why it is better\n* What makes it hard to copy\n|\n* First you do this\n* Then this happens\n* This is what you get\n=5\nT:The market is growing\nC 0 56 124 848 366|;2023,2024,2025,2026;Customers: 12,19,31,52\n=5\nT:How we get there\nO 26 60 200 270 110 4 20|Build\nO 25 306 200 290 110 5 20|Test\nO 25 572 200 290 110 6 20|Launch\nO 0 66 340 240 90 0 16|The first version with the three most important parts\nO 0 330 340 240 90 0 16|Fifty people who use it every day\nO 0 596 340 240 90 0 16|Open for everybody, with a clear price\n=6\nT:What we need from you\n" },
    { "Lesson", 4,
        "=0\nT:Topic of the lesson\nS:Subject, class, {date}\n=1\nT:What you will learn today\n* First goal\n* Second goal\n* Third goal\n=4\nT:The main idea\n. Explain it here in two or three short sentences, with words that everybody knows.\n=5\nT:How the parts belong together\nO 1 80 210 220 100 4 20|Cause\nO 1 370 210 220 100 5 20|What happens\nO 1 660 210 220 100 6 20|Result\nL 304 260 366 260 1\nL 594 260 656 260 1\nO 0 80 340 800 80 0 18|Write down one example of your own.\n=5\nT:Compare\nG 56 130 848 240|,First,Second;Size,small,large;Speed,fast,slow;Used for,…,…\n=2\nT:Your turn\nS:Work in pairs for ten minutes, then we compare\n" },
    { "Report", 3,
        "=0\nT:Report for the quarter\nS:Department, {date}\n=1\nT:In short\n* The most important result\n* What went well\n* What did not\n* What happens next\n=5\nT:Income and costs\nC 0 72 124 832 366|;First,Second,Third,Fourth;Income: 120,145,160,182;Costs: 90,94,101,110\n=5\nT:The numbers\nG 72 128 832 240|,First,Second,Third,Fourth;Income,120,145,160,182;Costs,90,94,101,110;Result,30,51,59,72\n=3\nT:Risks and chances\n* A risk\n* Another risk\n* What we do about it\n|\n* A chance\n* Another chance\n* What it needs\n=1\nT:Next steps\n* Task, person, until when\n* Task, person, until when\n* Task, person, until when\n" },
    { "Portfolio", 2,
        "=0\nT:Your name\nS:What you do\n=4\nT:About me\n. Two or three sentences about you, your way of working and what matters to you.\n=4\nT:First project\n* What was asked for\n* What you did\n* What came out of it\n=4\nT:Second project\n* What was asked for\n* What you did\n* What came out of it\n=6\nT:“Something nice that a client has said about you.”\n=2\nT:Let us talk\nS:you@example.com\n" },
    { "Event", 5,
        "=0\nT:Name of the event\nS:{date}, place\n=5\nT:The day\nG 56 124 848 330|Time,What,Where;10:00,Welcome,Hall;10:30,First talk,Hall;12:00,Lunch,Garden;13:30,Workshops,Rooms 1 to 4;17:00,Music and dinner,Terrace\n=3\nT:Good to know\n* How to get there\n* Where to park\n* What to bring\n|\n* Food and drinks\n* Children are welcome\n* Whom to ask\n=6\nT:We look forward to seeing you!\n" },
    { "Tech talk", 6,
        "=0\nT:> how it works\nS:your name, {date}\n=1\nT:Agenda\n* The problem\n* The design\n* The numbers\n* Questions\n=5\nT:Design\nO 0 90 190 200 80 2 18|client\nO 0 380 190 200 80 2 18|server\nO 29 670 175 180 110 2 18|storage\nL 294 230 376 230 4\nL 584 230 666 230 4\nO 0 90 320 760 90 0 18|Every request is answered from memory; the disk is only read when the server starts.\n=5\nT:Numbers\nC 2 56 130 848 350|;1,2,4,8,16;requests per second: 900,1750,3400,6500,11800\n=6\nT:Questions?\n" },
    { "Plan", 7,
        "=0\nT:Name of the project\nS:Plan, {date}\n=1\nT:Goal\n. What should be different when the project is finished, in one or two sentences.\n* How we notice that it worked\n* What does not belong to it\n=5\nT:The way\nO 26 60 170 210 90 4 18|January\nO 25 262 170 220 90 5 18|March\nO 25 474 170 220 90 6 18|June\nO 25 686 170 220 90 7 18|September\nO 0 60 280 200 130 0 15|Look around, talk to people, decide\nO 0 272 280 200 130 0 15|A first version that can be tried\nO 0 484 280 200 130 0 15|Improve what did not work\nO 0 696 280 200 130 0 15|Finish and hand over\n=5\nT:Who does what\nG 56 130 848 240|Task,Person,Until;First task,Name,Date;Second task,Name,Date;Third task,Name,Date\n" },
};
int ntemplates(void) { return LEN(TMPL); }
const char *template_name(int k) { return TMPL[k].name; }

static const char *day_of(const char *s) {
    static char o[600];
    int n = 0;
    time_t now = time(NULL);
    struct tm m;
    localtime_r(&now, &m);
    while (*s && *s != '\n' && n < 500) {
        if (!strncmp(s, "{date}", 6)) {
            char t[60];
            strftime(t, sizeof(t), "%d %B %Y", &m);
            n += sprintf(o + n, "%s", *t == '0' ? t + 1 : t);
            s += 6;
        } else o[n++] = *s++;
    }
    o[n] = 0;
    return o;
}

static void append_para(struct obj *o, const char *s, int list, int level, bool first) {
    struct rdoc *t = o->t;
    struct para *p = rp_new(t, 0);
    p->a.list = list;
    p->a.level = level;
    struct cattr a = t->st[0].c;
    a.size = box_size(t, level);
    p->r[0].a = a;
    rp_add(p, s, -1, a);
    if (first) {
        rp_free(t->p[0]);
        t->p[0] = p;
    } else rd_push(t, p);
}

static struct obj *role_of(struct slide *s, int role, int nth) {
    for (int i = 0; i < s->n; i++)
        if (s->o[i]->role == role && !nth--) return s->o[i];
    return NULL;
}

void deck_build(struct deck *d, const char *text) {
    while (d->ns) slide_drop(d, d->ns - 1);
    struct slide *s = NULL;
    int body = 0;
    bool first = true;
    for (const char *p = text; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        const char *v = day_of(p);
        if (*v == '=') {
            s = slide_new(d, atoi(v + 1));
            slide_put(d, d->ns, s);
            body = 0;
            first = true;
            continue;
        }
        if (!s) continue;
        int kind, n = 0;
        float x, y, w, h, fs = 0;
        int col = 0;
        struct obj *o;
        if (!strncmp(v, "T:", 2) || !strncmp(v, "S:", 2)) {
            if ((o = role_of(s, *v == 'T' ? RO_TITLE : RO_SUB, 0))) {
                append_para(o, v + 2, 0, 0, true);
                rd_ready(o->t);
            }
        } else if (*v == '|') {
            body++;
            first = true;
        } else if (!strncmp(v, "N:", 2)) {
            s->notes = notes_new();
            append_para(&(struct obj){ .t = s->notes }, v + 2, 0, 0, true);
            rd_ready(s->notes);
        } else if (*v == '*' || *v == '.') {
            bool two = v[1] == '*';
            if ((o = role_of(s, RO_BODY, body))) {
                append_para(o, v + (two ? 3 : 2), *v == '*' ? LS_BULLET : 0, two, first);
                rd_ready(o->t);
                first = false;
            }
        } else if (*v == 'O' && sscanf(v, "O %d %f %f %f %f %d %f%n", &kind, &x, &y, &w, &h, &col, &fs, &n) >= 7) {
            o = obj_text(d, s, OB_BOX);
            o->shape = kind;
            memcpy(o->adj, SHAPES[kind].a, sizeof(o->adj));
            o->x = x;
            o->y = y;
            o->w = w;
            o->h = h;
            o->fill = col ? theme_color(d->dz, col) : 0;
            o->lw = 0;
            o->va = col ? VA_M : VA_T;
            o->fit = FIT_SHRINK;
            o->t->st[0].c.size = fs * 2;
            o->t->st[0].p.align = col ? A_CENTER : A_LEFT;
            if (col) o->t->ink = on_color(o->fill);
            if (v[n] == '|') append_para(o, v + n + 1, 0, 0, true);
            o->t->p[0]->a.align = o->t->st[0].p.align;
            rd_ready(o->t);
            obj_add(s, o);
        } else if (*v == 'L' && sscanf(v, "L %f %f %f %f %d", &x, &y, &w, &h, &col) == 5) {
            o = obj_new(OB_LINE);
            line_set(o, (float[]){ x, y, w, h });
            o->line = theme_color(d->dz, col);
            o->lw = 2.5f;
            o->tail = AH_ARROW;
            obj_add(s, o);
        } else if (*v == 'G' && sscanf(v, "G %f %f %f %f%n", &x, &y, &w, &h, &n) >= 4) {
            const char *t = v + n + 1;
            int rows = 1, cols = 1;
            for (const char *e = t; *e; e++) {
                rows += *e == ';';
                if (rows == 1) cols += *e == ',';
            }
            o = obj_new(OB_TABLE);
            o->x = x;
            o->y = y;
            o->w = w;
            o->h = h;
            obj_table(d, s, o, rows, cols);
            for (int i = 0; i < o->t->np; i++) {
                int l = strcspn(t, ",;");
                struct para *q = o->t->p[i];
                rp_add(q, t, l, q->r[0].a);
                t += l;
                if (*t) t++;
            }
            rd_ready(o->t);
            rd_layout(o->t);
            o->h = o->t->height;
            obj_add(s, o);
        } else if (*v == 'C' && sscanf(v, "C %d %f %f %f %f%n", &kind, &x, &y, &w, &h, &n) >= 5) {
            o = obj_new(OB_CHART);
            o->x = x;
            o->y = y;
            o->w = w;
            o->h = h;
            o->bk = bk_new();
            const char *t = v + n + 1;
            char name[80];
            int l = strcspn(t, ";");
            snprintf(name, sizeof(name), "%.*s", l, t);
            t += l + (t[l] != 0);
            int col_ = 0, rows = 0;
            while (*t) {
                l = strcspn(t, ";");
                int r = 1, at = 0;
                if (col_) {
                    at = strcspn(t, ":");
                    cell_type(o->bk, 0, 0, col_, sfmt("%.*s", at, t));
                    at += 2;
                }
                while (at <= l) {
                    int m = strcspn(t + at, ",;");
                    cell_type(o->bk, 0, r++, col_, sfmt("%s%.*s", col_ ? "" : "'", m, t + at));
                    at += m + 1;
                    if (at > l) break;
                }
                rows = MAX(rows, r - 1);
                col_++;
                t += l + (t[l] != 0);
            }
            obj_chart(d, o, kind);
            snprintf(o->ch->title, sizeof(o->ch->title), "%s", name);
            o->ch->data = (struct area){ 0, 0, rows, col_ - 1 };
            o->ch->legend = col_ > 2;
            bk_ready(o->bk);
            obj_add(s, o);
        }
    }
    if (!d->ns) slide_put(d, 0, slide_new(d, 0));
    deck_ready(d);
}

struct deck *template_deck(int k) {
    struct deck *d = deck_new(TMPL[k].design);
    deck_build(d, TMPL[k].text);
    return d;
}
