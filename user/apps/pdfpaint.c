// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the commands of a page and paints what they say, see pdfpaint.h. Everything outside of the present band is left
// out as early as possible, so that running a page several times costs little.
#include "pdfpaint.h"
#include "pdfnote.h"

enum {
    B_NORMAL,
    B_MULTIPLY,
    B_SCREEN,
    B_OVERLAY,
    B_DARKEN,
    B_LIGHTEN,
    B_DODGE,
    B_BURN,
    B_HARD,
    B_SOFT,
    B_DIFF,
    B_EXCL,
    B_HUE,
    B_SAT,
    B_COLOR,
    B_LUM
};
static const char *const BLENDS[] = { "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "ColorDodge",
    "ColorBurn", "HardLight", "SoftLight", "Difference", "Exclusion", "Hue", "Saturation", "Color", "Luminosity" };

struct cmask {
    int ref, x, y, w, h;
    u8 m[];
};
struct clip {
    int ref, x0, y0, x1, y1;
    struct cmask *m;
    bool odd;  // no upright box
};
struct smask {
    int ref, x, y, w, h;
    u8 out;  // where nothing was painted
    u8 m[];
};
struct ink {
    struct cspace *cs;
    u32 rgb;
    const struct obj *pat;
    int num;
    bool none;
};
struct gs {
    struct gs *up;
    float m[6];
    struct clip *clip;
    struct smask *sm;
    struct ink f, s;
    struct pen pen;
    float fa, sa;
    int blend;
    struct pfont *font;
    float size, tc, tw, th, tl, rise;
    int mode;
    bool masked;
};
struct shades {
    struct shades *next;
    const struct obj *o;
    bool ok;
    struct shade s;
};
struct cell {  // one piece of a pattern, painted once
    struct cell *next;
    const struct obj *o;
    float m[6];
    u32 rgb;
    int w, h;
    u32 px[];
};

struct prjob {
    struct pdfin *d;
    struct pdpage page;
    int w, h, y0, y1, cx0, cx1;
    float base[6], home[6];
    unsigned what;
    const struct prhook *hook;
    struct layer *to;
    struct gs *g, *spare;
    struct shape sh;
    struct ppath path, letters;  // letters: text that becomes a clip
    float px, py;
    int want;  // the path becomes a clip: 1, by the even-odd rule: 2
    struct mem keep;
    struct cspace *spaces;
    struct shades *shades;
    struct cell *cells;
    float tm[6], lm[6];
    int deep, fixed, incell, letter;
    int marks, hidden;  // nesting of marked parts, and from which one on nothing is shown
    u8 *mix;
    u32 *row;
    u8 *raw;
    int cmix;
    int op;
    bool top;
    i64 from;
    u64 left;              // commands
    struct nplace *notes;  // of the page
    int nnotes;
    int turn;            // of the page, 0 90 180 270
    bool listed, stale;  // stale: the fields need new pictures
};

static void run(struct prjob *j, struct flow *f, const struct obj *res);
static void form(struct prjob *j, const struct obj *o, const struct obj *res, const float *m);
#define BLANK(j) ((j)->what & PR_BLANK)
#define SEEKS(j) \
    (BLANK(j) && (j)->hook && ((j)->hook->shape || (j)->hook->picture))  // somebody wants to know what can be seen

// ---- clips
// ------------------------------------------------------------------------------------------------------------------
static void clip_drop(struct clip *c) {
    if (!c || --c->ref) return;
    if (c->m && !--c->m->ref) free(c->m);
    free(c);
}

static struct clip *clip_make(int x0, int y0, int x1, int y1, struct cmask *m) {
    struct clip *c = malloc(sizeof(*c));
    if (!c) abort();
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    *c = (struct clip){ 1, x0, y0, x1, y1, m, m != NULL };
    if (m) m->ref++;
    return c;
}

static void clip_box(struct prjob *j, int x0, int y0, int x1, int y1) {
    struct clip *o = j->g->clip;
    j->g->clip = clip_make(MAX(o->x0, x0), MAX(o->y0, y0), MIN(o->x1, x1), MIN(o->y1, y1), o->m);
    j->g->clip->odd |= o->odd;
    clip_drop(o);
}

static void mask_span(void *arg, int y, int x0, int x1, const u8 *cov) {
    struct cmask *m = arg;
    memcpy(m->m + (size_t)(y - m->y) * m->w + x0 - m->x, cov, x1 - x0);
}

static void clip_shape(struct prjob *j, bool eo) {  // what lies in j->sh
    struct clip *o = j->g->clip;
    struct shape *s = &j->sh;
    int x0 = o->x0, y0 = o->y0, x1 = o->x0, y1 = o->y0;
    if (s->n) {
        x0 = MAX(o->x0, (int)floorf(clampf(s->x0, -1e6f, 1e6f))),
        x1 = MIN(o->x1, (int)ceilf(clampf(s->x1, -1e6f, 1e6f)));
        y0 = MAX(o->y0, (int)floorf(clampf(s->y0, -1e6f, 1e6f))),
        y1 = MIN(o->y1, (int)ceilf(clampf(s->y1, -1e6f, 1e6f)));
    }
    if (x1 <= x0 || y1 <= y0) {
        j->g->clip = clip_make(o->x0, o->y0, o->x0, o->y0, NULL);
        clip_drop(o);
        return;
    }
    struct cmask *m = calloc(1, sizeof(*m) + (size_t)(x1 - x0) * (y1 - y0));
    if (!m) abort();
    m->x = x0, m->y = y0, m->w = x1 - x0, m->h = y1 - y0;
    sh_scan(s, x0, y0, x1, y1, eo, mask_span, m);
    if (o->m)
        for (int y = y0; y < y1; y++) {
            u8 *a = m->m + (size_t)(y - y0) * m->w;
            const u8 *b = o->m->m + (size_t)(y - o->m->y) * o->m->w + x0 - o->m->x;
            for (int x = 0; x < m->w; x++) a[x] = (a[x] * b[x] + 127) / 255;
        }
    j->g->clip = clip_make(x0, y0, x1, y1, m);
    clip_drop(o);
}

bool pr_box(const struct ppath *p, const float *m, float *b) {
    bool a = fabsf(m[1]) < 1e-5f && fabsf(m[2]) < 1e-5f, c = fabsf(m[0]) < 1e-5f && fabsf(m[3]) < 1e-5f;
    int n = p->n;
    if ((!a && !c) || n < 4 || p->op[0] != P_M) return false;
    if (p->op[n - 1] == P_Z) n--;
    if (n == 5 && (fabsf(p->v[8] - p->v[0]) > 1e-4f || fabsf(p->v[9] - p->v[1]) > 1e-4f)) return false;
    if (n != 4 && n != 5) return false;
    for (int i = 1; i < n; i++)
        if (p->op[i] != P_L) return false;
    const float *v = p->v;
    bool h = v[1] == v[3] && v[2] == v[4] && v[5] == v[7] && v[6] == v[0],
         u = v[0] == v[2] && v[3] == v[5] && v[4] == v[6] && v[7] == v[1];
    if (!h && !u) return false;
    mat_box(m, (float[]){ v[0], v[1], v[4], v[5] }, b);
    return true;
}

static void clip_path(struct prjob *j, const struct ppath *p, const float *m, bool eo) {
    float b[4];
    if (pr_box(p, m, b)) {
        for (int i = 0; i < 4; i++) b[i] = clampf(b[i], -1e6f, 1e6f);
        clip_box(j, floorf(b[0] + .01f), floorf(b[1] + .01f), ceilf(b[2] - .01f), ceilf(b[3] - .01f));
        return;
    }
    sh_reset(&j->sh, j->g->clip->y0, j->g->clip->y1);
    sh_path(&j->sh, p, m);
    clip_shape(j, eo);
}

static bool path_box(const struct ppath *p, const float *m, float *b) {
    b[0] = b[1] = 1e30f, b[2] = b[3] = -1e30f;
    for (int i = 0; i + 1 < p->nv; i += 2) {
        float x, y;
        mat_pt(m, p->v[i], p->v[i + 1], &x, &y);
        b[0] = MIN(b[0], x), b[1] = MIN(b[1], y), b[2] = MAX(b[2], x), b[3] = MAX(b[3], y);
    }
    return b[2] >= b[0] && b[3] >= b[1];
}

static void clip_rough(struct prjob *j, const struct ppath *p, const float *m) {  // the box around it will do
    float b[4];
    if (!path_box(p, m, b)) b[0] = b[1] = b[2] = b[3] = 0;
    for (int i = 0; i < 4; i++) b[i] = clampf(b[i], -1e6f, 1e6f);
    clip_box(j, floorf(b[0] + .01f), floorf(b[1] + .01f), ceilf(b[2] - .01f), ceilf(b[3] - .01f));
    if (!pr_box(p, m, b)) j->g->clip->odd = true;
}

// ---- state
// --------------------------------------------------------------------------------------------------------------------
static void sm_drop(struct smask *s) {
    if (s && !--s->ref) free(s);
}

static void push(struct prjob *j) {
    struct gs *n = j->spare;
    if (n) j->spare = n->up;
    else if (!(n = malloc(sizeof(*n)))) abort();
    *n = *j->g;
    n->up = j->g;
    n->clip->ref++;
    if (n->sm) n->sm->ref++;
    j->g = n;
}

static void pop(struct prjob *j) {
    struct gs *g = j->g;
    clip_drop(g->clip), sm_drop(g->sm);
    j->g = g->up;
    g->up = j->spare, j->spare = g;
}

static void ink_set(struct ink *k, struct cspace *cs, const float *v) {
    float z[FN_OUT];
    if (!v) cs_first(cs, z), v = z;
    k->cs = cs, k->pat = NULL, k->num = 0;
    k->none = cs->kind == CS_TINT && cs->none;
    k->rgb = cs->kind == CS_PATTERN ? 0 : cs_rgb(cs, v);
}

// ---- mixing colours
// -----------------------------------------------------------------------------------------------------------
static inline u32 times8(u32 p, u32 t) {  // all four parts times t / 255
    u32 a = (p & 0xFF00FF) * t + 0x800080, b = (p >> 8 & 0xFF00FF) * t + 0x800080;
    a = (a + (a >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF;
    b = (b + (b >> 8 & 0xFF00FF)) & 0xFF00FF00;
    return a | b;
}
static inline u32 onto(u32 s, u32 d) { return s + times8(d, 255 - (s >> 24)); }

static void solid(u32 *d, const u8 *m, int n, u32 rgb, int al) {
    u32 s = 0xFF000000 | rgb;
    if (!m) {
        if (al == 255)
            for (int i = 0; i < n; i++) d[i] = s;
        else {
            u32 q = times8(s, al);
            for (int i = 0; i < n; i++) d[i] = onto(q, d[i]);
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        if (!m[i]) {
            u64 z;
            while (i + 8 <= n && (memcpy(&z, m + i, 8), !z)) i += 8;
            if (i >= n) return;
            if (!m[i]) continue;
        }
        u32 t = al == 255 ? m[i] : (m[i] * al + 127) / 255;
        if (t == 255) d[i] = s;
        else if (t) d[i] = onto(times8(s, t), d[i]);
    }
}

static inline int lum(int r, int g, int b) { return (r * 77 + g * 151 + b * 28) >> 8; }

static void with_lum(int *c, int l) {
    int d = l - lum(c[0], c[1], c[2]);
    for (int i = 0; i < 3; i++) c[i] += d;
    int y = lum(c[0], c[1], c[2]), lo = MIN(c[0], MIN(c[1], c[2])), hi = MAX(c[0], MAX(c[1], c[2]));
    for (int i = 0; i < 3; i++) {
        if (lo < 0 && y != lo) c[i] = y + (c[i] - y) * y / (y - lo);
        if (hi > 255 && hi != y) c[i] = y + (c[i] - y) * (255 - y) / (hi - y);
        c[i] = CLAMP(c[i], 0, 255);
    }
}

static void with_sat(int *c, int s) {
    int lo = MIN(c[0], MIN(c[1], c[2])), hi = MAX(c[0], MAX(c[1], c[2]));
    for (int i = 0; i < 3; i++) c[i] = hi > lo ? (c[i] - lo) * s / (hi - lo) : 0;
}

static int blend1(int mode, int b, int s) {  // 0 .. 255
    switch (mode) {
    case B_MULTIPLY: return (b * s + 127) / 255;
    case B_SCREEN: return b + s - (b * s + 127) / 255;
    case B_OVERLAY: return blend1(B_HARD, s, b);
    case B_DARKEN: return MIN(b, s);
    case B_LIGHTEN: return MAX(b, s);
    case B_DODGE: return !b ? 0 : s >= 255 ? 255 : MIN(255, b * 255 / (255 - s));
    case B_BURN: return b >= 255 ? 255 : !s ? 0 : 255 - MIN(255, (255 - b) * 255 / s);
    case B_HARD: return s < 128 ? (b * 2 * s + 127) / 255 : blend1(B_SCREEN, b, 2 * s - 255);
    case B_SOFT: {
        float x = b / 255.f, y = s / 255.f;
        if (y <= .5f) return (x - (1 - 2 * y) * x * (1 - x)) * 255 + .5f;
        float e = x <= .25f ? ((16 * x - 12) * x + 4) * x : sqrtf(x);
        return (x + (2 * y - 1) * (e - x)) * 255 + .5f;
    }
    case B_DIFF: return abs(b - s);
    case B_EXCL: return b + s - (2 * b * s + 127) / 255;
    }
    return s;
}

static u32 behind(const struct layer *l, int x, int y) {  // what is under a pixel, together with the layers below
    u32 p = l->px[(size_t)(y - l->y0) * l->w + x - l->x0];
    const struct layer *u = l->under;
    if (l->alone || !u || p >> 24 == 255 || x < u->x0 || y < u->y0 || x >= u->x0 + u->w || y >= u->y0 + u->h) return p;
    return onto(p, behind(u, x, y));
}

static u32 blended(int mode, u32 back, u32 s) {  // both premultiplied; the colour of s that is painted then
    int ab = back >> 24, as = s >> 24;
    if (!ab || !as) return s;
    int b[3], c[3], r[3];
    for (int i = 0; i < 3; i++) {
        b[i] = MIN(255, ((int)(back >> (16 - 8 * i) & 255) * 255 + ab / 2) / ab);
        c[i] = MIN(255, ((int)(s >> (16 - 8 * i) & 255) * 255 + as / 2) / as);
    }
    if (mode < B_HUE)
        for (int i = 0; i < 3; i++) r[i] = blend1(mode, b[i], c[i]);
    else {
        int sb = MAX(b[0], MAX(b[1], b[2])) - MIN(b[0], MIN(b[1], b[2])),
            ss = MAX(c[0], MAX(c[1], c[2])) - MIN(c[0], MIN(c[1], c[2]));
        if (mode == B_HUE) memcpy(r, c, sizeof(r)), with_sat(r, sb), with_lum(r, lum(b[0], b[1], b[2]));
        else if (mode == B_SAT) memcpy(r, b, sizeof(r)), with_sat(r, ss), with_lum(r, lum(b[0], b[1], b[2]));
        else if (mode == B_COLOR) memcpy(r, c, sizeof(r)), with_lum(r, lum(b[0], b[1], b[2]));
        else memcpy(r, b, sizeof(r)), with_lum(r, lum(c[0], c[1], c[2]));
    }
    u32 o = (u32)as << 24;
    for (int i = 0; i < 3; i++) {
        int v = (c[i] * (255 - ab) + r[i] * ab + 127) / 255;
        o |= (u32)((v * as + 127) / 255) << (16 - 8 * i);
    }
    return o;
}

struct brush {
    struct prjob *j;
    const struct clip *c;
    const struct smask *sm;
    int blend;
    float alpha;
    u32 rgb;
    const u32 *src;  // or a picture that lies at sx, sy
    int sx, sy, sw, sh;
    const struct shade *sd;
    float inv[6];
};

static void room(struct prjob *j, int n) {
    if (n + 16 <= j->cmix) return;
    free(j->mix), free(j->row);
    j->cmix = n + 16;
    j->mix = malloc(j->cmix), j->row = malloc(j->cmix * sizeof(u32));
    if (!j->mix || !j->row) abort();
}

static void span(void *arg, int y, int x0, int x1, const u8 *cov) {
    const struct brush *b = arg;
    struct prjob *j = b->j;
    struct layer *l = j->to;
    const struct clip *c = b->c;
    int a = MAX(x0, MAX(l->x0, c->x0)), z = MIN(x1, MIN(l->x0 + l->w, c->x1)), n;
    if (y < MAX(l->y0, c->y0) || y >= MIN(l->y0 + l->h, c->y1)) return;
    if (b->src) {
        a = MAX(a, b->sx), z = MIN(z, b->sx + b->sw);
        if (y < b->sy || y >= b->sy + b->sh) return;
    }
    n = z - a;
    if (n <= 0) return;
    const u8 *m = cov ? cov + a - x0 : NULL;
    if (c->m) {
        const u8 *q = c->m->m + (size_t)(y - c->m->y) * c->m->w + a - c->m->x;
        if (m)
            for (int i = 0; i < n; i++) j->mix[i] = (m[i] * q[i] + 127) / 255;
        m = m ? j->mix : q;
    }
    if (b->sm) {
        const struct smask *s = b->sm;
        for (int i = 0; i < n; i++) {
            int x = a + i,
                v = x >= s->x && x < s->x + s->w && y >= s->y && y < s->y + s->h
                ? s->m[(size_t)(y - s->y) * s->w + x - s->x]
                : s->out;
            j->mix[i] = m ? (m[i] * v + 127) / 255 : v;
        }
        m = j->mix;
    }
    u32 *d = l->px + (size_t)(y - l->y0) * l->w + a - l->x0;
    int al = clampf(b->alpha, 0, 1) * 255 + .5f;
    if (!b->src && !b->sd && !b->blend) {
        solid(d, m, n, b->rgb, al);
        return;
    }
    const u32 *s = j->row;
    if (b->src) s = b->src + (size_t)(y - b->sy) * b->sw + a - b->sx;
    else if (b->sd) shade_row(b->sd, b->inv, a, y, n, j->row);
    else
        for (int i = 0; i < n; i++) j->row[i] = 0xFF000000 | b->rgb;
    for (int i = 0; i < n; i++) {
        u32 t = m ? m[i] : 255, p = s[i];
        if (!t || !p) continue;
        if (al != 255) t = (t * al + 127) / 255;
        if (b->blend) p = blended(b->blend, behind(l, a + i, y), p);
        if (t != 255) p = times8(p, t);
        d[i] = p >> 24 == 255 ? p : onto(p, d[i]);
    }
}

// ---- layers
// ---------------------------------------------------------------------------------------------------------------------
static struct layer *layer_push(struct prjob *j, int x0, int y0, int x1, int y1, bool alone) {
    struct layer *l = calloc(1, sizeof(*l));
    if (!l) abort();
    l->x0 = x0, l->y0 = y0, l->w = MAX(1, x1 - x0), l->h = MAX(1, y1 - y0), l->alone = alone, l->under = j->to;
    l->px = calloc((size_t)l->w * l->h, 4);
    if (!l->px) abort();
    j->to = l;
    room(j, l->w);
    return l;
}

static struct layer *layer_pop(struct prjob *j) {
    struct layer *l = j->to;
    j->to = l->under;
    return l;
}

static void layer_free(struct layer *l) { free(l->px), free(l); }

static void layer_put(struct prjob *j, const struct layer *l, float alpha) {  // onto the one below, as the state says
    struct brush b = { .j = j,
        .c = j->g->clip,
        .sm = j->g->sm,
        .blend = j->g->blend,
        .alpha = alpha,
        .src = l->px,
        .sx = l->x0,
        .sy = l->y0,
        .sw = l->w,
        .sh = l->h };
    for (int y = l->y0; y < l->y0 + l->h; y++) span(&b, y, l->x0, l->x0 + l->w, NULL);
}

// a new state for things that start afresh: patterns, masks
static void fresh(struct prjob *j, const float *m, struct clip *c) {
    struct gs *g = j->g;
    clip_drop(g->clip), sm_drop(g->sm);
    struct gs *up = g->up;
    memset(g, 0, sizeof(*g));
    g->up = up, g->clip = c;
    memcpy(g->m, m, sizeof(g->m));
    ink_set(&g->f, cs_plain(1), NULL), ink_set(&g->s, cs_plain(1), NULL);
    g->pen.w = 1, g->pen.miter = 10, g->fa = g->sa = g->th = 1;
}

// what the running commands have to find unchanged when something else ran in between
struct held {
    struct ppath path, letters;
    struct shape sh;
    float px, py, tm[6], lm[6], home[6];
    int want, fixed, marks, hidden;
};
static struct held hold(struct prjob *j) {
    struct held h = { j->path, j->letters, j->sh, j->px, j->py, { 0 }, { 0 }, { 0 }, j->want, j->fixed, j->marks,
        j->hidden };
    memcpy(h.tm, j->tm, sizeof(h.tm)), memcpy(h.lm, j->lm, sizeof(h.lm)), memcpy(h.home, j->home, sizeof(h.home));
    memset(&j->path, 0, sizeof(j->path)), memset(&j->letters, 0, sizeof(j->letters)), memset(&j->sh, 0, sizeof(j->sh));
    j->want = 0, j->marks = 0, j->hidden = j->hidden ? -1 : 0;
    return h;
}
static void unhold(struct prjob *j, struct held *h) {
    pp_free(&j->path), pp_free(&j->letters), sh_free(&j->sh);
    j->path = h->path, j->letters = h->letters, j->sh = h->sh;
    j->px = h->px, j->py = h->py, j->want = h->want, j->fixed = h->fixed, j->marks = h->marks, j->hidden = h->hidden;
    memcpy(j->tm, h->tm, sizeof(h->tm)), memcpy(j->lm, h->lm, sizeof(h->lm)), memcpy(j->home, h->home, sizeof(h->home));
}

// ---- patterns
// -------------------------------------------------------------------------------------------------------------------
static struct shade *shade_of(struct prjob *j, const struct obj *o, const struct obj *res) {
    for (struct shades *s = j->shades; s; s = s->next)
        if (s->o == o) return s->ok ? &s->s : NULL;
    struct shades *s = mem_get(&j->keep, sizeof(*s));
    s->o = o, s->next = j->shades, j->shades = s;
    s->ok = shade_load(j->d, &j->keep, &j->spaces, o, res, &s->s);
    return s->ok ? &s->s : NULL;
}

static bool brush_shade(
    struct prjob *j, struct brush *b, struct shade *s, const float *m, const int *box, struct layer **made) {
    if (s->type < 4) {
        b->sd = s;
        return mat_inv(b->inv, m);
    }
    struct layer *l = layer_push(j, box[0], box[1], box[2], box[3], true);
    if (s->back)
        for (int i = 0; i < l->w * l->h; i++) l->px[i] = 0xFF000000 | s->bg;
    shade_mesh(j->d, s, m, l->px, l->x0, l->y0, l->w, l->h);
    layer_pop(j);
    b->src = l->px, b->sx = l->x0, b->sy = l->y0, b->sw = l->w, b->sh = l->h;
    *made = l;
    return true;
}

static void tile_run(
    struct prjob *j, const struct obj *o, const float *m, const float *bb, const struct ink *k, bool colored) {
    push(j);
    memcpy(j->g->m, m, sizeof(j->g->m));
    struct ppath p = { 0 };
    pp_add(&p, P_M, (float[]){ bb[0], bb[1] }), pp_add(&p, P_L, (float[]){ bb[2], bb[1] });
    pp_add(&p, P_L, (float[]){ bb[2], bb[3] }), pp_add(&p, P_L, (float[]){ bb[0], bb[3] }), pp_add(&p, P_Z, NULL);
    clip_path(j, &p, m, false);
    pp_free(&p);
    if (!colored) j->g->f.rgb = j->g->s.rgb = k->rgb, j->fixed = 1;
    else j->fixed = 0;
    struct clip *c = j->g->clip;
    if (c->x1 > c->x0 && c->y1 > c->y0) {
        memcpy(j->home, m, sizeof(j->home));
        struct flow *f = pd_flow(j->d, o, NULL, NULL);
        const struct obj *res = pd_get(j->d, o, "Resources");
        if (f) run(j, f, res);
    }
    pop(j);
}

static bool brush_tiles(struct prjob *j, struct brush *b, const struct ink *k, const int *box, struct layer **made) {
    const struct obj *o = k->pat;
    float bb[4], m[6] = { 1, 0, 0, 1, 0, 0 }, inv[6], area[4];
    struct pdfin *d = j->d;
    if (pd_floats(d, pd_get(d, o, "BBox"), bb, 4) < 4 || j->deep > 8) return false;
    if (bb[0] > bb[2]) bb[0] += bb[2], bb[2] = bb[0] - bb[2], bb[0] -= bb[2];
    if (bb[1] > bb[3]) bb[1] += bb[3], bb[3] = bb[1] - bb[3], bb[1] -= bb[3];
    float xs = fabs(pd_num(pd_get(d, o, "XStep"), 0)), ys = fabs(pd_num(pd_get(d, o, "YStep"), 0));
    if (!(xs > 1e-4f)) xs = bb[2] - bb[0];
    if (!(ys > 1e-4f)) ys = bb[3] - bb[1];
    if (!(xs > 1e-4f) || !(ys > 1e-4f)) return false;
    pd_floats(d, pd_get(d, o, "Matrix"), m, 6);
    mat_mul(m, m, j->home);
    if (!mat_inv(inv, m)) return false;
    mat_box(inv, (float[]){ box[0], box[1], box[2], box[3] }, area);
    int i0 = floorf((area[0] - bb[2]) / xs), i1 = ceilf((area[2] - bb[0]) / xs), k0 = floorf((area[1] - bb[3]) / ys),
        k1 = ceilf((area[3] - bb[1]) / ys);
    bool colored = pd_int(pd_get(d, o, "PaintType"), 1) != 2;
    float sx = hypotf(m[0], m[1]) * xs, sy = hypotf(m[2], m[3]) * ys;  // size of a step in pixels
    struct held h = hold(j);
    j->deep++, j->incell++;
    double many = (double)(i1 - i0 + 1) * (k1 - k0 + 1);
    struct layer *l;
    if (many <= 30 || sx * sy > 400000) {
        l = layer_push(j, box[0], box[1], box[2], box[3], true);
        push(j);
        fresh(j, m, clip_make(box[0], box[1], box[2], box[3], NULL));
        for (int y = k0; y <= k1 && many < 2000; y++)
            for (int x = i0; x <= i1 && !d->stop; x++) {
                float t[6] = { 1, 0, 0, 1, x * xs, y * ys };
                mat_mul(t, t, m);
                tile_run(j, o, t, bb, k, colored);
            }
        pop(j);
        layer_pop(j);
    } else {
        int cw = CLAMP((int)rintf(sx), 1, 2000), ch = CLAMP((int)rintf(sy), 1, 2000);
        struct cell *c = j->cells;
        while (c && !(c->o == o && !memcmp(c->m, m, 16) && c->rgb == (colored ? 0 : k->rgb))) c = c->next;
        if (!c) {
            c = mem_get(&j->keep, sizeof(*c) + (size_t)cw * ch * 4);
            memcpy(c->m, m, sizeof(m));
            c->o = o, c->rgb = colored ? 0 : k->rgb, c->w = cw, c->h = ch, c->next = j->cells, j->cells = c;
            struct layer *t = layer_push(j, 0, 0, cw, ch, true);
            float q[6] = { cw / xs, 0, 0, ch / ys, -bb[0] * cw / xs, -bb[1] * ch / ys };
            push(j);
            fresh(j, q, clip_make(0, 0, cw, ch, NULL));
            int ox = MIN(4, (int)ceilf((bb[2] - bb[0]) / xs - .001f) - 1),
                oy = MIN(4, (int)ceilf((bb[3] - bb[1]) / ys - .001f) - 1);
            for (int y = -MAX(oy, 0); y <= 0; y++)  // pieces that reach into the next ones
                for (int x = -MAX(ox, 0); x <= 0; x++) {
                    float w[6] = { 1, 0, 0, 1, x * xs, y * ys };
                    mat_mul(w, w, q);
                    tile_run(j, o, w, bb, k, colored);
                }
            pop(j);
            layer_pop(j);
            memcpy(c->px, t->px, (size_t)cw * ch * 4);
            layer_free(t);
        }
        l = layer_push(j, box[0], box[1], box[2], box[3], true);
        layer_pop(j);
        for (int y = 0; y < l->h; y++) {
            u32 *out = l->px + (size_t)y * l->w;
            float u, v, du = inv[0] / xs * c->w, dv = inv[1] / ys * c->h;
            mat_pt(inv, l->x0 + .5f, l->y0 + y + .5f, &u, &v);
            u = (u - bb[0]) / xs * c->w, v = (v - bb[1]) / ys * c->h;
            for (int x = 0; x < l->w; x++, u += du, v += dv) {
                int a = (int)floorf(u + 1e-3f) % c->w, e = (int)floorf(v + 1e-3f) % c->h;
                out[x] = c->px[(size_t)(e < 0 ? e + c->h : e) * c->w + (a < 0 ? a + c->w : a)];
            }
        }
    }
    j->deep--, j->incell--;
    unhold(j, &h);
    b->src = l->px, b->sx = l->x0, b->sy = l->y0, b->sw = l->w, b->sh = l->h;
    *made = l;
    return true;
}

// what an ink paints with; box: the pixels that are wanted
static bool brush_of(
    struct prjob *j, const struct ink *k, float alpha, const int *box, struct brush *b, struct layer **made) {
    *b = (struct brush){ .j = j, .c = j->g->clip, .sm = j->g->sm, .blend = j->g->blend, .alpha = alpha, .rgb = k->rgb };
    *made = NULL;
    if (k->none) return false;
    if (!k->pat) return k->cs->kind != CS_PATTERN || j->fixed;
    if (pd_int(pd_get(j->d, k->pat, "PatternType"), 1) == 2) {
        struct shade *s = shade_of(j, pd_get(j->d, k->pat, "Shading"), &pd_nil);
        float m[6] = { 1, 0, 0, 1, 0, 0 };
        pd_floats(j->d, pd_get(j->d, k->pat, "Matrix"), m, 6);
        mat_mul(m, m, j->home);
        return s && brush_shade(j, b, s, m, box, made);
    }
    return brush_tiles(j, b, k, box, made);
}

static void fill_shape(struct prjob *j, const struct ink *k, float alpha, bool eo) {
    struct shape *s = &j->sh;
    const struct clip *c = j->g->clip;
    if (!s->n || s->x1 <= c->x0 || s->x0 >= c->x1 || c->y0 >= c->y1) return;
    int box[4] = { MAX(c->x0, (int)floorf(clampf(s->x0, -1e6f, 1e6f))),
        MAX(c->y0, (int)floorf(clampf(s->y0, -1e6f, 1e6f))), MIN(c->x1, (int)ceilf(clampf(s->x1, -1e6f, 1e6f))),
        MIN(c->y1, (int)ceilf(clampf(s->y1, -1e6f, 1e6f))) };
    if (box[0] >= box[2] || box[1] >= box[3]) return;
    struct brush b;
    struct layer *made;
    if (brush_of(j, k, alpha, box, &b, &made)) sh_scan(s, box[0], box[1], box[2], box[3], eo, span, &b);
    if (made) layer_free(made);
}

static void sh_op(struct prjob *j, const struct obj *o, const struct obj *res) {
    const struct clip *c = j->g->clip;
    struct shade *s = shade_of(j, o, res);
    if (!s || c->x0 >= c->x1 || c->y0 >= c->y1) return;
    struct brush b = { .j = j, .c = c, .sm = j->g->sm, .blend = j->g->blend, .alpha = j->g->fa };
    struct layer *made = NULL;
    bool back = s->back;
    s->back = false;
    if (brush_shade(j, &b, s, j->g->m, (int[]){ c->x0, c->y0, c->x1, c->y1 }, &made))
        for (int y = c->y0; y < c->y1; y++) span(&b, y, c->x0, c->x1, NULL);
    s->back = back;
    if (made) layer_free(made);
}

// ---- paths
// -----------------------------------------------------------------------------------------------------------------------
static bool seen_box(const struct prjob *j, float *b, bool *cut) {  // the part of a box that is not cut off
    const struct clip *c = j->g->clip;
    float a[4] = { MAX(b[0], c->x0), MAX(b[1], c->y0), MIN(b[2], c->x1), MIN(b[3], c->y1) };
    *cut = a[0] > b[0] + 1.5f || a[1] > b[1] + 1.5f || a[2] < b[2] - 1.5f || a[3] < b[3] - 1.5f;
    if (a[2] < a[0] || a[3] < a[1] || c->x0 >= c->x1 || c->y0 >= c->y1) return false;
    memcpy(b, a, sizeof(a));
    return true;
}

static bool tell(struct prjob *j, bool fill, bool eo, bool stroke) {  // true: nobody wants to see it
    struct gs *g = j->g;
    struct prshape s = { &j->path, g->m, { 0 }, fill, stroke, eo, false,
        g->masked || g->blend || (fill && g->f.pat) || (stroke && g->s.pat), g->clip->odd, g->f.rgb, g->s.rgb, g->fa,
        g->sa, &g->pen };
    if (!path_box(&j->path, g->m, s.box)) return false;
    float e = stroke ? MAX(hypotf(g->m[0], g->m[1]), hypotf(g->m[2], g->m[3])) * g->pen.w / 2 : 0;
    s.box[0] -= e, s.box[1] -= e, s.box[2] += e, s.box[3] += e;
    return seen_box(j, s.box, &s.cut) && j->hook->shape(j->hook->arg, &s);
}

static bool away(const struct prjob *j, float more) {  // the path is outside of what can be seen
    const struct clip *c = j->g->clip;
    const float *m = j->g->m, *v = j->path.v;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i + 1 < j->path.nv; i += 2) {
        float x = m[0] * v[i] + m[2] * v[i + 1] + m[4], y = m[1] * v[i] + m[3] * v[i + 1] + m[5];
        x0 = MIN(x0, x), y0 = MIN(y0, y), x1 = MAX(x1, x), y1 = MAX(y1, y);
    }
    return x1 + more < c->x0 || x0 - more > c->x1 || y1 + more < c->y0 || y0 - more > c->y1;
}

static void paint(struct prjob *j, bool fill, bool eo, bool stroke) {
    struct gs *g = j->g;
    if (j->path.n && !j->hidden) {
        bool off = j->hook && j->hook->shape && (fill || stroke) && tell(j, fill, eo, stroke);
        float wide = MAX(hypotf(g->m[0], g->m[1]), hypotf(g->m[2], g->m[3])) * g->pen.w;
        if (!off && !(j->what & (PR_BLANK | PR_NOSHAPES)) && g->clip->x1 > g->clip->x0 && g->clip->y1 > g->clip->y0 &&
            !away(j, 2 + (stroke ? wide * MAX(g->pen.miter, 2) : 0))) {
            if (fill) {
                sh_reset(&j->sh, g->clip->y0, g->clip->y1);
                if (!sh_boxes(&j->sh, &j->path, g->m)) sh_path(&j->sh, &j->path, g->m);
                fill_shape(j, &g->f, g->fa, eo);
            }
            if (stroke) {
                sh_reset(&j->sh, g->clip->y0, g->clip->y1);
                sh_stroke(&j->sh, &j->path, g->m, &g->pen);
                fill_shape(j, &g->s, g->sa, false);
            }
        }
    }
    if (j->want && !BLANK(j)) clip_path(j, &j->path, g->m, j->want == 2);
    else if (j->want && SEEKS(j)) clip_rough(j, &j->path, g->m);
    j->want = 0;
    pp_reset(&j->path);
}

// ---- text
// ------------------------------------------------------------------------------------------------------------------------
static void letter3(
    struct prjob *j, struct pfont *f, int code, const float *g) {  // a letter that is a small page of its own
    const struct obj *o = f->proc[code] ? pd_load(j->d, f->proc[code]) : &pd_nil;
    if (o->t != O_STREAM || j->deep > 6) return;
    float m[6], b[4];
    mat_mul(m, f->m, g);
    const struct clip *c = j->g->clip;
    float s = MAX(fabsf(f->box[2] - f->box[0]) + fabsf(f->box[3] - f->box[1]), 0);
    if (s > 0 && s * mat_scale(m) < 4000) {
        mat_box(m, f->box, b);
        float e = 2 + (b[3] - b[1]);
        if (b[3] + e < c->y0 || b[1] - e > c->y1 || b[2] + e < c->x0 || b[0] - e > c->x1) return;
    } else {
        float e = 6 * MAX(hypotf(g[0], g[1]), hypotf(g[2], g[3]));
        if (g[5] + e < c->y0 || g[5] - e > c->y1 || g[4] + e < c->x0 || g[4] - e > c->x1) return;
    }
    struct flow *q = pd_flow(j->d, o, NULL, NULL);
    if (!q) return;
    struct held h = hold(j);
    push(j);
    memcpy(j->g->m, m, sizeof(m));
    memcpy(j->home, m, sizeof(m));
    j->deep++, j->incell++;
    const struct obj *font = f->num ? pd_load(j->d, f->num) : &pd_nil;
    j->g->s = j->g->f;
    run(j, q, pd_get(j->d, font, "Resources"));
    j->deep--, j->incell--;
    pop(j);
    unhold(j, &h);
}

static void show(struct prjob *j, const u8 *s, int n) {
    struct gs *g = j->g;
    struct pfont *f = g->font;
    if (!f) return;
    bool blank =
        j->what & (PR_BLANK | PR_NOTEXT) || j->hidden || g->clip->x1 <= g->clip->x0 || g->clip->y1 <= g->clip->y0;
    bool gather = !blank && f->kind != FK_T3 && (g->f.pat || g->mode >= 4);
    int mode = g->mode & 3;
    if (gather && !g->mode) sh_reset(&j->sh, g->clip->y0, g->clip->y1);
    while (n > 0) {
        u32 code, cid;
        int k = pf_next(f, s, n, &code, &cid);
        if (k <= 0) break;
        float w = pf_width(f, code, cid), base[6] = { g->size * g->th, 0, 0, g->size, 0, g->rise }, m[6], tx = 0,
              ty = 0;
        float gap = g->tc + (k == 1 && s[0] == 32 ? g->tw : 0);
        s += k, n -= k;
        if (f->vertical)
            base[4] = -w / 2 * g->size * g->th, base[5] = g->rise - f->dw2[0] * g->size, ty = f->dw2[1] * g->size + gap;
        else tx = (w * g->size + gap) * g->th;
        mat_mul(m, base, j->tm), mat_mul(m, m, g->m);
        if (j->hook && j->hook->glyph && !j->hidden) {
            float adv[4], z[6];
            mat_mul(z, j->tm, g->m);
            adv[0] = tx * z[0] + ty * z[2], adv[1] = tx * z[1] + ty * z[3];
            u32 u[8];
            struct prglyph q = { u, pf_unicode(f, code, cid, u), m[4], m[5], adv[0], adv[1], m[2], m[3], f, g->f.rgb,
                code, g->mode, j->top ? j->op : -1, j->letter, hypotf(m[2], m[3]), g->size ? w + gap / g->size : 0,
                g->size ? g->tc / g->size : 0, g->size ? g->tw / g->size : 0, s - k, k };
            j->hook->glyph(j->hook->garg ? j->hook->garg : j->hook->arg, &q);
        }
        j->letter++;
        if (!blank) {
            float e = 4 * MAX(fabsf(m[0]) + fabsf(m[2]), fabsf(m[1]) + fabsf(m[3])) + 2;
            const struct clip *c = g->clip;
            bool near = m[5] + e > c->y0 && m[5] - e < c->y1 && m[4] + e > c->x0 && m[4] - e < c->x1;
            if (f->kind == FK_T3) {
                if (mode != 3 && code < 256) letter3(j, f, code, m);
            } else if (near || g->mode >= 4) {
                float st = 1;
                const struct ppath *p = pf_outline(f, code, cid, &st);
                if (p) {
                    if (st != 1) m[0] *= st, m[1] *= st;
                    if (gather && !g->mode) sh_path(&j->sh, p, m);
                    else {
                        if (mode == 0 || mode == 2) {
                            sh_reset(&j->sh, c->y0, c->y1);
                            sh_path(&j->sh, p, m);
                            fill_shape(j, &g->f, g->fa, false);
                        }
                        if (mode == 1 || mode == 2) {
                            struct pen pen = g->pen;
                            float a = mat_scale(g->m), z = mat_scale(m);
                            if (z > 0) {
                                pen.w *= a / z;
                                for (int i = 0; i < pen.nd; i++) pen.dash[i] *= a / z;
                                sh_reset(&j->sh, c->y0, c->y1);
                                sh_stroke(&j->sh, p, m, &pen);
                                fill_shape(j, &g->s, g->sa, false);
                            }
                        }
                        if (g->mode >= 4) {
                            const float *v = p->v;
                            for (int i = 0; i < p->n; i++) {
                                static const u8 N[] = { 1, 1, 2, 3, 0 };
                                float q[6];
                                for (int t = 0; t < N[p->op[i]]; t++, v += 2)
                                    mat_pt(m, v[0], v[1], &q[t * 2], &q[t * 2 + 1]);
                                pp_add(&j->letters, p->op[i], q);
                            }
                        }
                    }
                }
            }
        }
        mat_mul(j->tm, (float[]){ 1, 0, 0, 1, tx, ty }, j->tm);
        if (j->d->stop) return;
    }
    if (gather && !g->mode) fill_shape(j, &g->f, g->fa, false);
}

static void text_end(struct prjob *j) {
    if (!j->letters.n) return;
    if (!BLANK(j)) {
        static const float ONE[6] = { 1, 0, 0, 1, 0, 0 };
        sh_reset(&j->sh, j->g->clip->y0, j->g->clip->y1);
        sh_path(&j->sh, &j->letters, ONE);
        clip_shape(j, false);
    }
    pp_reset(&j->letters);
}

// ---- pictures
// ----------------------------------------------------------------------------------------------------------------------
struct shown {
    struct prjob *j;
    const struct obj *o, *mo, *res;
    int num, mnum;
    struct pcursor *c, *a;
    struct brush *b;
    u8 *raw, *cov, *al;
    u32 *px;
    bool matte;
    int mc[3];
    u32 last, last_rgb;
};

static bool row_of(struct shown *s, struct pcursor **c, const struct obj *o, int num, int y, u8 *out) {
    if (pic_row(*c, y, out)) return true;
    // the file was read further than this: once more from the start
    float m[6];
    bool mask = (*c)->mask;
    memcpy(m, (*c)->m, sizeof(m));
    pic_done(s->j->d, *c, 1 << 30);
    *c = pic_open(s->j->d, &s->j->keep, &s->j->spaces, s->res, o, 0, m, mask);
    if (*c) (*c)->num = num;
    return *c && pic_row(*c, y, out);
}

static void shown_row(void *arg, int y, int x0, int x1, const u8 *cov) {
    struct shown *s = arg;
    if (!s->c || y < s->c->y0 || y >= s->c->y1 || !row_of(s, &s->c, s->o, s->num, y, s->raw)) return;
    const struct pcursor *c = s->c;
    int w = c->x1 - c->x0;
    if (c->mask) {
        const u8 *m = s->raw;
        if (cov) {
            memset(s->cov, 0, w);
            for (int x = MAX(x0, c->x0); x < MIN(x1, c->x1); x++)
                s->cov[x - c->x0] = (cov[x - x0] * s->raw[x - c->x0] + 127) / 255;
            m = s->cov;
        }
        span(s->b, y, c->x0, c->x1, m);
        return;
    }
    const u8 *m = NULL;
    if (s->a) {
        memset(s->cov, 0, w);
        if (y >= s->a->y0 && y < s->a->y1 && row_of(s, &s->a, s->mo, s->mnum, y, s->al)) {
            int n = s->a->n, off = c->x0 - s->a->x0, aw = s->a->x1 - s->a->x0;
            for (int x = 0; x < w; x++) {
                int i = CLAMP(x + off, 0, aw - 1);
                s->cov[x] = n == 1 ? s->al[i] : s->al[i * n];
            }
        }
        m = s->cov;
    } else if (cov) memset(s->cov, 255, w), m = s->cov;
    if (cov)
        for (int x = 0; x < w; x++) {
            int i = x + c->x0;
            s->cov[x] = i >= x0 && i < x1 ? (s->cov[x] * cov[i - x0] + 127) / 255 : 0;
        }
    const u8 *p = s->raw;
    u32 *o = s->px;
    if (s->matte && s->a && c->n == 3)
        for (int x = 0; x < w; x++)
            if (s->cov[x])
                for (int k = 0; k < 3; k++)
                    s->raw[x * 3 + k] = CLAMP(s->mc[k] + (s->raw[x * 3 + k] - s->mc[k]) * 255 / s->cov[x], 0, 255);
    if (c->n == 1)
        for (int x = 0; x < w; x++) o[x] = 0xFF000000 | p[x] * 0x10101u;
    else if (c->n == 3)
        for (int x = 0; x < w; x++, p += 3) o[x] = 0xFF000000 | p[0] << 16 | p[1] << 8 | p[2];
    else if (c->alpha)
        for (int x = 0; x < w; x++, p += 4) o[x] = (u32)p[3] << 24 | p[0] << 16 | p[1] << 8 | p[2];
    else
        for (int x = 0; x < w; x++, p += 4) {
            u32 v = (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
            if (v != s->last)
                s->last = v,
                s->last_rgb = 0xFF000000 | cmyk_rgb(p[0] / 255.f, p[1] / 255.f, p[2] / 255.f, p[3] / 255.f);
            o[x] = s->last_rgb;
        }
    s->b->src = o, s->b->sx = c->x0, s->b->sy = y, s->b->sw = w, s->b->sh = 1;
    span(s->b, y, c->x0, c->x1, m);
}

static void image(struct prjob *j, const struct obj *o, int num, const struct obj *res) {
    struct gs *g = j->g;
    struct pdfin *d = j->d;
    if (j->hidden) return;
    const struct clip *c = g->clip;
    float b[4];
    mat_box(g->m, (float[]){ 0, 0, 1, 1 }, b);
    if (j->hook && j->hook->picture) {
        const struct obj *im = pd_get(d, o, "ImageMask");
        if (im->t == O_NULL) im = pd_get(d, o, "IM");
        struct prpic p = { o, res, num, g->m, { b[0], b[1], b[2], b[3] }, false, g->masked || g->blend || g->fa < .999f,
            im->t == O_BOOL && im->v, g->f.rgb, g->fa };
        if (seen_box(j, p.box, &p.cut) && j->hook->picture(j->hook->arg, &p)) return;
    }
    if (BLANK(j)) return;
    if (c->x0 >= c->x1 || c->y0 >= c->y1 || !(b[2] > c->x0 && b[0] < c->x1 && b[3] > c->y0 - 1 && b[1] < c->y1 + 1))
        return;
    const struct obj *im = pd_get(d, o, "ImageMask");
    if (im->t == O_NULL) im = pd_get(d, o, "IM");
    bool mask = im->t == O_BOOL && im->v;
    if (j->incell) num = 0;
    struct shown s = { .j = j, .o = o, .res = res, .num = num, .last = 1, .last_rgb = 0 };
    s.c = pic_open(d, &j->keep, &j->spaces, res, o, num, g->m, mask);
    if (!s.c) return;
    if (!mask) {
        const struct obj *raw = pd_raw(o, "SMask");
        const struct obj *sm = pd_real(d, raw);
        if (sm->t != O_STREAM) raw = pd_raw(o, "Mask"), sm = pd_real(d, raw);
        else {
            float v[FN_OUT] = { 0 };
            const struct obj *mt = pd_get(d, sm, "Matte"), *cr = pd_raw(o, "ColorSpace");
            struct cspace *cs = mt->t == O_ARR ? cs_load(d, &j->keep, &j->spaces, cr, res, 0) : NULL;
            if (cs && pd_floats(d, mt, v, FN_OUT) >= cs->n && cs->kind != CS_PATTERN) {
                u32 q = cs_rgb(cs, v);
                s.matte = true, s.mc[0] = q >> 16, s.mc[1] = q >> 8 & 255, s.mc[2] = q & 255;
            }
        }
        if (sm->t == O_STREAM) {
            s.mo = sm, s.mnum = raw->t == O_REF && !j->incell ? raw->ref : 0;
            s.a = pic_open(d, &j->keep, &j->spaces, res, sm, s.mnum, g->m,
                pd_get(d, sm, "ImageMask")->t == O_BOOL && pd_get(d, sm, "ImageMask")->v);
        }
    }
    int w = s.c->x1 - s.c->x0;
    struct brush br = { .j = j, .c = c, .sm = g->sm, .blend = g->blend, .alpha = g->fa };
    struct layer *made = NULL;
    int box[4] = { MAX(c->x0, s.c->x0), MAX(c->y0, s.c->y0), MIN(c->x1, s.c->x1), MIN(c->y1, s.c->y1) };
    bool ok = box[0] < box[2] && box[1] < box[3];
    s.raw = malloc((size_t)w * 4 + 16), s.cov = malloc(w + 16), s.px = malloc(((size_t)w + 16) * 4);
    s.al = s.a ? malloc((size_t)(s.a->x1 - s.a->x0) * 4 + 16) : NULL;
    if (!s.raw || !s.cov || !s.px || (s.a && !s.al)) abort();
    if (ok && mask) ok = brush_of(j, &g->f, g->fa, box, &br, &made);
    s.b = &br;
    room(j, w);
    if (ok) {
        const float *m = g->m;
        bool square = (fabsf(m[1]) < 1e-3f && fabsf(m[2]) < 1e-3f) || (fabsf(m[0]) < 1e-3f && fabsf(m[3]) < 1e-3f);
        if (square)
            for (int y = box[1]; y < box[3] && !d->stop; y++) shown_row(&s, y, 0, 0, NULL);
        else {
            struct shape keep = j->sh;
            memset(&j->sh, 0, sizeof(j->sh));
            sh_reset(&j->sh, box[1], box[3]);
            float x[4], y[4];
            for (int i = 0; i < 4; i++) mat_pt(m, i == 1 || i == 2, i > 1, &x[i], &y[i]);
            for (int i = 0; i < 4; i++) sh_edge(&j->sh, x[i], y[i], x[(i + 1) & 3], y[(i + 1) & 3]);
            sh_scan(&j->sh, box[0], box[1], box[2], box[3], false, shown_row, &s);
            sh_free(&j->sh);
            j->sh = keep;
        }
    }
    if (made) layer_free(made);
    if (s.c) pic_done(d, s.c, j->y1);
    if (s.a) pic_done(d, s.a, j->y1);
    free(s.raw), free(s.cov), free(s.px), free(s.al);
}

static bool plain_byte(int c) { return (c >= 32 && c < 127) || c == '\n' || c == '\r' || c == '\t'; }
static bool space_byte(int c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || !c; }

static void inline_image(struct prjob *j, struct lex *l, const struct obj *res) {
    struct obj kv[64];
    int n = 0;
    for (;;) {
        struct obj o = lex_next(l);
        if (o.t == O_KEY) {
            if (!strcmp(l->key, "ID")) break;
            if (o.n < 0 || !strcmp(l->key, "EI")) return;
            continue;
        }
        if (n < 64) kv[n++] = o;
    }
    struct ostream st = { .dict = { O_DICT, n / 2, { .a = kv } } };
    for (int i = 0; i + 1 < n; i += 2)
        if (kv[i].t != O_NAME) st.dict.n = i / 2, n = 0;
    struct obj o = { O_STREAM, 0, { .st = &st } };
    lex_byte(l);
    int w, h;
    bool ok = pic_size(j->d, &o, &w, &h);
    const struct obj *f = pd_get(j->d, &o, "Filter");
    if (f->t == O_NULL) f = pd_get(j->d, &o, "F");
    size_t want = 0, cap = 1024, k = 0;
    if (ok && (f->t == O_NULL || (f->t == O_ARR && !f->n))) {
        const struct obj *im = pd_get(j->d, &o, "ImageMask"), *cs = pd_raw(&o, "ColorSpace"),
                         *b = pd_get(j->d, &o, "BitsPerComponent");
        if (im->t == O_NULL) im = pd_get(j->d, &o, "IM");
        if (cs->t == O_NULL) cs = pd_raw(&o, "CS");
        if (b->t == O_NULL) b = pd_get(j->d, &o, "BPC");
        bool mask = im->t == O_BOOL && im->v;
        struct cspace *c = mask || cs->t == O_NULL ? NULL : cs_load(j->d, &j->keep, &j->spaces, cs, res, 0);
        want = (((size_t)w * (c ? c->n : 1) * (mask ? 1 : CLAMP(pd_int(b, 8), 1, 16)) + 7) / 8) * h;
    }
    u8 *b = malloc(cap);
    if (!b) abort();
    for (;;) {
        int c = lex_byte(l);
        if (c < 0) break;
        if (k == cap) {
            u8 *t = cap < 64u << 20 ? realloc(b, cap *= 2) : NULL;
            if (!t) break;
            b = t;
        }
        b[k++] = c;
        if (k >= want + 2 && c == 'I' && b[k - 2] == 'E' && (k < 3 || space_byte(b[k - 3]) || want)) {
            int left = l->e - l->p;
            bool end = !left || space_byte(*l->p);
            for (int i = 0; i < left && i < 12; i++) end &= plain_byte(l->p[i]) || !l->p[i];
            if (end) {
                k -= 2;
                break;
            }
        }
    }
    st.mem = b, st.len = k;
    if (ok) image(j, &o, 0, res);
    free(b);
}

// ---- parts of a page that are painted as one
// ------------------------------------------------------------------------------------------
static bool mixes(struct prjob *j, const struct obj *res, int deep) {  // is there a blend mode in these resources?
    const struct obj *e = pd_get(j->d, res, "ExtGState"), *x = pd_get(j->d, res, "XObject");
    if (e->t == O_DICT)
        for (int i = 0; i < e->n; i++) {
            const struct obj *b = pd_get(j->d, &e->a[i * 2 + 1], "BM");
            if (b->t == O_ARR) b = pd_at(j->d, b, 0);
            if (b->t == O_NAME && strcmp(b->s, "Normal") && strcmp(b->s, "Compatible")) return true;
        }
    if (deep < 3 && x->t == O_DICT && x->n < 100)
        for (int i = 0; i < x->n; i++) {
            const struct obj *r = pd_get(j->d, &x->a[i * 2 + 1], "Resources");
            if (r->t == O_DICT && mixes(j, r, deep + 1)) return true;
        }
    return false;
}

static void box_path(struct ppath *p, const float *b) {
    pp_add(p, P_M, (float[]){ b[0], b[1] }), pp_add(p, P_L, (float[]){ b[2], b[1] });
    pp_add(p, P_L, (float[]){ b[2], b[3] }), pp_add(p, P_L, (float[]){ b[0], b[3] }), pp_add(p, P_Z, NULL);
}

static void form(struct prjob *j, const struct obj *o, const struct obj *res, const float *more) {
    struct pdfin *d = j->d;
    if (j->deep > 14 || o->t != O_STREAM) return;
    const struct obj *own = pd_get(d, o, "Resources"), *grp = pd_get(d, o, "Group");
    if (own->t == O_DICT) res = own;
    float m[6] = { 1, 0, 0, 1, 0, 0 }, b[4];
    pd_floats(d, pd_get(d, o, "Matrix"), m, 6);
    if (more) mat_mul(m, m, more);
    struct held h = hold(j);
    push(j);
    struct gs *g = j->g;
    mat_mul(g->m, m, g->m);
    memcpy(j->home, g->m, sizeof(j->home));
    if (pd_floats(d, pd_get(d, o, "BBox"), b, 4) == 4 && (!BLANK(j) || SEEKS(j))) {
        struct ppath p = { 0 };
        box_path(&p, (float[]){ MIN(b[0], b[2]), MIN(b[1], b[3]), MAX(b[0], b[2]), MAX(b[1], b[3]) });
        if (BLANK(j)) clip_rough(j, &p, g->m);
        else clip_path(j, &p, g->m, false);
        pp_free(&p);
    }
    const struct clip *c = g->clip;
    bool seen = BLANK(j) || (c->x1 > c->x0 && c->y1 > c->y0), layer = false;
    if (seen && !BLANK(j) && pd_is(pd_get(d, grp, "S"), "Transparency")) {
        const struct obj *i = pd_get(d, grp, "I"), *k = pd_get(d, grp, "K");
        bool alone = i->t == O_BOOL && i->v;
        layer = g->fa < .999f || g->blend || g->sm || ((alone || (k->t == O_BOOL && k->v)) && mixes(j, res, 0));
        if (layer) {
            layer_push(j, c->x0, c->y0, c->x1, c->y1, alone);
            push(j);  // inside, everything starts at its normal value
            g = j->g;
            g->fa = g->sa = 1, g->blend = 0;
            sm_drop(g->sm), g->sm = NULL;
            struct clip *t = clip_make(g->clip->x0, g->clip->y0, g->clip->x1, g->clip->y1, NULL);
            clip_drop(g->clip), g->clip = t;
        }
    }
    struct flow *f = seen ? pd_flow(d, o, NULL, NULL) : NULL;
    if (f) {
        bool top = j->top;
        j->top = false, j->deep++;
        run(j, f, res);
        j->top = top, j->deep--;
    }
    if (layer) {
        pop(j);
        struct layer *l = layer_pop(j);
        layer_put(j, l, j->g->fa);
        layer_free(l);
    }
    pop(j);
    unhold(j, &h);
}

static bool nothing(struct pdfin *d, const struct obj *o) {  // a form without any command
    u8 b[64];
    struct flow *f = pd_flow(d, o, NULL, NULL);
    int n = f ? flow_all(f, b, sizeof(b)) : 0;
    flow_close(f);
    for (int i = 0; i < n; i++)
        if (b[i] > 32 && b[i] != 'q' && b[i] != 'Q') return false;
    return n < (int)sizeof(b);
}

static void soft_mask(struct prjob *j, const struct obj *o) {
    struct pdfin *d = j->d;
    struct gs *g = j->g;
    sm_drop(g->sm), g->sm = NULL;
    const struct obj *grp = pd_get(d, o, "G");
    if (o->t != O_DICT || grp->t != O_STREAM || BLANK(j) || j->deep > 8 || nothing(d, grp)) return;
    const struct clip *c = g->clip;
    int w = c->x1 - c->x0, h = c->y1 - c->y0;
    if (w <= 0 || h <= 0) return;
    bool bright = !pd_is(pd_get(d, o, "S"), "Alpha");
    struct layer *l = layer_push(j, c->x0, c->y0, c->x1, c->y1, true);
    u32 back = 0;
    if (bright) {
        float v[FN_OUT] = { 0 };
        struct cspace *cs =
            cs_load(d, &j->keep, &j->spaces, pd_raw(pd_get(d, grp, "Group"), "CS"), pd_get(d, grp, "Resources"), 0);
        if (cs && cs->kind != CS_PATTERN && pd_floats(d, pd_get(d, o, "BC"), v, FN_OUT) >= cs->n) back = cs_rgb(cs, v);
        for (int i = 0; i < l->w * l->h; i++) l->px[i] = 0xFF000000 | back;
    }
    float m[6];
    memcpy(m, g->m, sizeof(m));
    struct held hd = hold(j);
    int fixed = j->fixed;
    j->fixed = 0;
    push(j);
    fresh(j, m, clip_make(l->x0, l->y0, l->x0 + l->w, l->y0 + l->h, NULL));
    j->deep++, j->incell++;
    // the group is painted without being mixed as a group: nothing lies under it
    bool top = j->top;
    j->top = false;
    form(j, grp, pd_get(d, grp, "Resources"), NULL);
    j->top = top;
    j->deep--, j->incell--;
    pop(j);
    j->fixed = fixed;
    unhold(j, &hd);
    layer_pop(j);
    struct smask *s = malloc(sizeof(*s) + (size_t)l->w * l->h);
    if (!s) abort();
    *s = (struct smask){ 1, l->x0, l->y0, l->w, l->h, bright ? lum(back >> 16, back >> 8 & 255, back & 255) : 0 };
    u8 map[256];
    struct func *tr = fn_load(d, &j->keep, pd_get(d, o, "TR"), 0);
    for (int i = 0; i < 256; i++) {
        float v = i / 255.f, out[FN_OUT] = { v };
        if (tr && tr->m == 1) fn_eval(tr, &v, out);
        map[i] = clampf(out[0], 0, 1) * 255 + .5f;
    }
    for (int i = 0; i < l->w * l->h; i++) {
        u32 p = l->px[i];
        s->m[i] = map[bright ? lum(p >> 16 & 255, p >> 8 & 255, p & 255) : p >> 24];
    }
    s->out = map[s->out];
    layer_free(l);
    j->g->sm = s;
}

static void ext_state(struct prjob *j, const struct obj *e) {
    struct pdfin *d = j->d;
    struct gs *g = j->g;
    if (e->t != O_DICT) return;
    for (int i = 0; i < e->n; i++) {
        const char *k = e->a[i * 2].s;
        const struct obj *v = pd_real(d, &e->a[i * 2 + 1]);
        if (!strcmp(k, "LW")) g->pen.w = pd_num(v, g->pen.w);
        else if (!strcmp(k, "LC")) g->pen.cap = pd_int(v, 0);
        else if (!strcmp(k, "LJ")) g->pen.join = pd_int(v, 0);
        else if (!strcmp(k, "ML")) g->pen.miter = pd_num(v, 10);
        else if (!strcmp(k, "D") && v->t == O_ARR && v->n >= 1) {
            g->pen.nd = pd_floats(d, pd_at(d, v, 0), g->pen.dash, 16);
            g->pen.phase = pd_num(pd_at(d, v, 1), 0);
        } else if (!strcmp(k, "Font") && v->t == O_ARR && v->n >= 2)
            g->font = pf_get(d, &v->a[0]), g->size = pd_num(pd_at(d, v, 1), 1);
        else if (!strcmp(k, "ca")) g->fa = clampf(pd_num(v, 1), 0, 1);
        else if (!strcmp(k, "CA")) g->sa = clampf(pd_num(v, 1), 0, 1);
        else if (!strcmp(k, "BM")) {
            g->blend = 0;
            for (int t = 0; t < (v->t == O_ARR ? v->n : 1); t++) {
                const char *s = pd_name(v->t == O_ARR ? pd_at(d, v, t) : v);
                int b = 0;
                while (b < (int)LEN(BLENDS) && strcmp(BLENDS[b], s)) b++;
                if (b < (int)LEN(BLENDS)) {
                    g->blend = b;
                    break;
                }
            }
        } else if (!strcmp(k, "SMask")) {
            g->masked = v->t == O_DICT;
            if (v->t == O_DICT) soft_mask(j, v);
            else sm_drop(g->sm), g->sm = NULL;
        }
    }
}

// ---- commands
// -----------------------------------------------------------------------------------------------------------------------------
#define K(a, b, c) ((u32)(u8)(a) | (u32)(u8)(b) << 8 | (u32)(u8)(c) << 16)

static void set_color(struct prjob *j, struct ink *k, const struct obj *v, int n, const struct obj *res) {
    float c[FN_OUT] = { 0 };
    int m = 0;
    if (j->fixed || !k->cs) return;
    for (int i = 0; i < n && m < FN_OUT; i++)
        if (v[i].t == O_NUM) c[m++] = v[i].v;
    if (n && v[n - 1].t == O_NAME) {
        const struct obj *r = pd_raw(pd_get(j->d, res, "Pattern"), v[n - 1].s);
        k->pat = pd_real(j->d, r), k->num = r->t == O_REF ? r->ref : 0;
        if (k->pat->t != O_DICT && k->pat->t != O_STREAM) k->pat = NULL;
        if (k->cs->kind == CS_PATTERN && k->cs->base && m) k->rgb = cs_rgb(k->cs->base, c);
        return;
    }
    if (k->cs->kind == CS_PATTERN) return;
    k->pat = NULL;
    k->rgb = cs_rgb(k->cs, c);
}

static void plain_color(struct prjob *j, struct ink *k, const struct obj *v, int n, int want) {
    float c[4] = { 0 };
    if (j->fixed) return;
    for (int i = 0; i < want && i < n; i++) c[i] = pd_num(&v[i], 0);
    ink_set(k, cs_plain(want), c);
}

static void next_line(struct prjob *j, float x, float y) {
    mat_mul(j->lm, (float[]){ 1, 0, 0, 1, x, y }, j->lm);
    memcpy(j->tm, j->lm, sizeof(j->tm));
}

static void command(
    struct prjob *j, const char *key, const struct obj *v, int n, const struct obj *res, struct gs *floor_) {
    struct gs *g = j->g;
    struct pdfin *d = j->d;
#define N(i) ((i) < n ? (float)pd_num(&v[i], 0) : 0)
    if (strlen(key) > 3) return;
    switch (K(key[0], key[1], key[1] ? key[2] : 0)) {
    // state
    case K('q', 0, 0): push(j); break;
    case K('Q', 0, 0):
        if (g != floor_) pop(j);
        break;
    case K('c', 'm', 0):
        if (n >= 6) mat_mul(g->m, (float[]){ N(0), N(1), N(2), N(3), N(4), N(5) }, g->m);
        break;
    case K('w', 0, 0): g->pen.w = fabsf(N(0)); break;
    case K('J', 0, 0): g->pen.cap = CLAMP((int)N(0), 0, 2); break;
    case K('j', 0, 0): g->pen.join = CLAMP((int)N(0), 0, 2); break;
    case K('M', 0, 0): g->pen.miter = MAX(1, N(0)); break;
    case K('d', 0, 0):
        g->pen.nd = n ? pd_floats(d, &v[0], g->pen.dash, 16) : 0;
        for (int i = 0; i < g->pen.nd; i++) g->pen.dash[i] = fabsf(g->pen.dash[i]);
        g->pen.phase = N(1);
        break;
    case K('g', 's', 0):
        if (n && v[0].t == O_NAME) ext_state(j, pd_get(d, pd_get(d, res, "ExtGState"), v[0].s));
        break;
    // paths
    case K('m', 0, 0):
        j->px = N(0), j->py = N(1);
        if (j->path.n && j->path.op[j->path.n - 1] == P_M) j->path.n--, j->path.nv -= 2;
        pp_add(&j->path, P_M, (float[]){ j->px, j->py });
        break;
    case K('l', 0, 0):
        if (!j->path.n) pp_add(&j->path, P_M, (float[]){ N(0), N(1) });
        pp_add(&j->path, P_L, (float[]){ j->px = N(0), j->py = N(1) });
        break;
    case K('c', 0, 0):
    case K('v', 0, 0):
    case K('y', 0, 0): {
        float a[6];
        if (*key == 'c')
            for (int i = 0; i < 6; i++) a[i] = N(i);
        else if (*key == 'v') a[0] = j->px, a[1] = j->py, a[2] = N(0), a[3] = N(1), a[4] = N(2), a[5] = N(3);
        else a[0] = N(0), a[1] = N(1), a[2] = a[4] = N(2), a[3] = a[5] = N(3);
        if (!j->path.n) pp_add(&j->path, P_M, a);
        pp_add(&j->path, P_C, a);
        j->px = a[4], j->py = a[5];
        break;
    }
    case K('h', 0, 0):
        if (j->path.n && j->path.op[j->path.n - 1] != P_Z) {
            pp_add(&j->path, P_Z, NULL);
            const float *q = j->path.v + j->path.nv;  // back at the start of this part
            static const u8 W[] = { 2, 2, 4, 6, 0 };
            for (int i = j->path.n - 1; i >= 0; i--) {
                q -= W[j->path.op[i]];
                if (j->path.op[i] == P_M) {
                    j->px = q[0], j->py = q[1];
                    break;
                }
            }
        }
        break;
    case K('r', 'e', 0): {
        float x = N(0), y = N(1), w = N(2), h = N(3);
        pp_add(&j->path, P_M, (float[]){ x, y }), pp_add(&j->path, P_L, (float[]){ x + w, y });
        pp_add(&j->path, P_L, (float[]){ x + w, y + h }), pp_add(&j->path, P_L, (float[]){ x, y + h }),
            pp_add(&j->path, P_Z, NULL);
        j->px = x, j->py = y;
        break;
    }
    case K('S', 0, 0): paint(j, false, false, true); break;
    case K('s', 0, 0): command(j, "h", NULL, 0, res, floor_), paint(j, false, false, true); break;
    case K('f', 0, 0):
    case K('F', 0, 0): paint(j, true, false, false); break;
    case K('f', '*', 0): paint(j, true, true, false); break;
    case K('B', 0, 0): paint(j, true, false, true); break;
    case K('B', '*', 0): paint(j, true, true, true); break;
    case K('b', 0, 0): command(j, "h", NULL, 0, res, floor_), paint(j, true, false, true); break;
    case K('b', '*', 0): command(j, "h", NULL, 0, res, floor_), paint(j, true, true, true); break;
    case K('n', 0, 0): paint(j, false, false, false); break;
    case K('W', 0, 0): j->want = 1; break;
    case K('W', '*', 0): j->want = 2; break;
    // colours
    case K('g', 0, 0): plain_color(j, &g->f, v, n, 1); break;
    case K('G', 0, 0): plain_color(j, &g->s, v, n, 1); break;
    case K('r', 'g', 0): plain_color(j, &g->f, v, n, 3); break;
    case K('R', 'G', 0): plain_color(j, &g->s, v, n, 3); break;
    case K('k', 0, 0): plain_color(j, &g->f, v, n, 4); break;
    case K('K', 0, 0): plain_color(j, &g->s, v, n, 4); break;
    case K('c', 's', 0):
    case K('C', 'S', 0):
        if (n && !j->fixed) {
            struct cspace *c = cs_load(d, &j->keep, &j->spaces, &v[0], res, 0);
            ink_set(*key == 'c' ? &g->f : &g->s, c ? c : cs_plain(1), NULL);
        }
        break;
    case K('s', 'c', 0):
    case K('s', 'c', 'n'): set_color(j, &g->f, v, n, res); break;
    case K('S', 'C', 0):
    case K('S', 'C', 'N'): set_color(j, &g->s, v, n, res); break;
    case K('s', 'h', 0):
        if (n && v[0].t == O_NAME && !j->hidden) {
            bool off = false;
            if (j->hook && j->hook->shape && g->clip->x1 > g->clip->x0 && g->clip->y1 > g->clip->y0) {
                const struct clip *c = g->clip;
                off = j->hook->shape(j->hook->arg,
                    &(struct prshape){ .m = g->m,
                        .box = { c->x0, c->y0, c->x1, c->y1 },
                        .fill = true,
                        .hard = true,
                        .odd = c->odd,
                        .fa = g->fa });
            }
            if (!off && !(j->what & (PR_BLANK | PR_NOSHAPES)))
                sh_op(j, pd_get(d, pd_get(d, res, "Shading"), v[0].s), res);
        }
        break;
    // text
    case K('B', 'T', 0): {
        static const float ONE[6] = { 1, 0, 0, 1, 0, 0 };
        memcpy(j->tm, ONE, sizeof(ONE)), memcpy(j->lm, ONE, sizeof(ONE));
        break;
    }
    case K('E', 'T', 0): text_end(j); break;
    case K('T', 'c', 0): g->tc = N(0); break;
    case K('T', 'w', 0): g->tw = N(0); break;
    case K('T', 'z', 0): g->th = N(0) / 100; break;
    case K('T', 'L', 0): g->tl = N(0); break;
    case K('T', 's', 0): g->rise = N(0); break;
    case K('T', 'r', 0): g->mode = CLAMP((int)N(0), 0, 7); break;
    case K('T', 'f', 0):
        if (n >= 1 && v[0].t == O_NAME) {
            const struct obj *r = pd_raw(pd_get(d, res, "Font"), v[0].s);
            if (r->t == O_NULL) r = pd_raw(pd_get(d, j->page.res, "Font"), v[0].s);
            g->font = r->t == O_NULL ? pf_plain(d, "Helvetica") : pf_get(d, r);
            g->size = N(1);
        }
        break;
    case K('T', 'd', 0): next_line(j, N(0), N(1)); break;
    case K('T', 'D', 0): g->tl = -N(1), next_line(j, N(0), N(1)); break;
    case K('T', 'm', 0):
        for (int i = 0; i < 6; i++) j->tm[i] = j->lm[i] = N(i);
        break;
    case K('T', '*', 0): next_line(j, 0, -g->tl); break;
    case K('T', 'j', 0):
        j->letter = 0;
        if (n && v[n - 1].t == O_STR) show(j, (const u8 *)v[n - 1].s, v[n - 1].n);
        break;
    case K('\'', 0, 0):
        next_line(j, 0, -g->tl), j->letter = 0;
        if (n && v[n - 1].t == O_STR) show(j, (const u8 *)v[n - 1].s, v[n - 1].n);
        break;
    case K('"', 0, 0):
        g->tw = N(0), g->tc = N(1);
        next_line(j, 0, -g->tl), j->letter = 0;
        if (n > 2 && v[2].t == O_STR) show(j, (const u8 *)v[2].s, v[2].n);
        break;
    case K('T', 'J', 0):
        j->letter = 0;
        if (n && v[0].t == O_ARR)
            for (int i = 0; i < v[0].n; i++) {
                const struct obj *o = &v[0].a[i];
                if (o->t == O_STR) show(j, (const u8 *)o->s, o->n);
                else if (o->t == O_NUM) {
                    float t = -o->v / 1000 * g->size;
                    bool down = g->font && g->font->vertical;
                    mat_mul(j->tm, (float[]){ 1, 0, 0, 1, down ? 0 : t * g->th, down ? t : 0 }, j->tm);
                }
            }
        break;
    case K('d', '1', 0):
        if (j->incell) j->fixed = 1;
        break;
    case K('d', '0', 0): break;
    // pictures and parts
    case K('D', 'o', 0):
        if (n && v[0].t == O_NAME && !j->hidden) {
            const struct obj *r = pd_raw(pd_get(d, res, "XObject"), v[0].s), *o = pd_real(d, r);
            if (o->t != O_STREAM || !pd_shown(d, pd_raw(o, "OC"))) break;
            if (pd_is(pd_get(d, o, "Subtype"), "Image")) image(j, o, r->t == O_REF ? r->ref : 0, res);
            else if (pd_is(pd_get(d, o, "Subtype"), "Form") || pd_get(d, o, "BBox")->t == O_ARR) form(j, o, res, NULL);
        }
        break;
    // marked parts
    case K('B', 'M', 'C'): j->marks++; break;
    case K('B', 'D', 'C'):
        j->marks++;
        if (!j->hidden && n >= 2 && pd_is(&v[0], "OC")) {
            const struct obj *oc = v[1].t == O_NAME ? pd_raw(pd_get(d, res, "Properties"), v[1].s) : &v[1];
            if (!pd_shown(d, oc)) j->hidden = j->marks;
        }
        break;
    case K('E', 'M', 'C'):
        if (j->hidden == j->marks && j->marks) j->hidden = 0;
        if (j->marks) j->marks--;
        break;
    }
#undef N
}

static void run(struct prjob *j, struct flow *f, const struct obj *res) {  // closes the flow
    struct lex l;
    struct mem m = { 0 };
    struct obj st[64];
    struct gs *floor_ = j->g;
    int n = 0;
    lex_flow(&l, j->d, &m, f);
    i64 from = -1;
    while (!j->d->stop && j->left) {
        struct obj o = lex_next(&l);
        if (o.t != O_KEY) {
            if (n == 64) memmove(st, st + 1, sizeof(st) - sizeof(*st)), n--;
            st[n++] = o;
            continue;
        }
        if (o.n < 0) break;
        j->left--;
        if (!strcmp(l.key, "BI")) inline_image(j, &l, res);
        else {
            char key[16];
            memcpy(key, l.key, 16);
            i64 to = lex_pos(&l);
            if (j->top && j->hook && j->hook->op) j->hook->op(j->hook->arg, j->op, key, st, n, from, to);
            command(j, key, st, n, res, floor_);
        }
        if (j->top) j->op++;
        from = lex_pos(&l);
        n = 0;
        mem_reset(&m);
    }
    while (j->g != floor_) pop(j);
    if (!j->top) j->marks = 0;
    lex_done(&l), mem_free(&m), flow_close(f);
    pp_reset(&j->path);
    pp_reset(&j->letters);
}

// ---- pages
// --------------------------------------------------------------------------------------------------------------------------------
struct fparts {  // the parts of a page one after the other
    struct flow f;
    struct pdfin *d;
    const struct obj *o;
    int i;
    struct flow *now;
    bool gap;
};

static int parts_read(struct flow *f, u8 *b, int n) {
    struct fparts *p = (void *)f;
    for (;;) {
        if (p->now) {
            int k = p->now->read(p->now, b, n);
            if (k > 0) return k;
            flow_close(p->now), p->now = NULL;
            b[0] = '\n';
            return 1;
        }
        if (p->o->t == O_STREAM) {
            if (p->i++) return 0;
            p->now = pd_flow(p->d, p->o, NULL, NULL);
        } else {
            if (p->o->t != O_ARR || p->i >= p->o->n) return 0;
            p->now = pd_flow(p->d, pd_at(p->d, p->o, p->i++), NULL, NULL);
        }
    }
}

static void parts_close(struct flow *f) { flow_close(((struct fparts *)f)->now); }

struct flow *pr_contents(struct pdfin *d, const struct obj *page) {
    struct fparts *p = calloc(1, sizeof(*p));
    if (!p) abort();
    p->f.read = parts_read, p->f.close = parts_close, p->d = d, p->o = pd_get(d, page, "Contents");
    return &p->f;
}

struct nplace {  // a note: its object, or 0 and its number in the list; the rows it is on
    int num, at, y0, y1;
};

static void forget(struct prjob *j) {  // nothing is held now: objects can be read again
    pd_trim(j->d);
    mem_free(&j->keep);
    j->spaces = NULL, j->shades = NULL, j->cells = NULL;
    pd_page(j->d, pd_page_of(j->d, j->page.num), &j->page);
}

static void notes_list(struct prjob *j) {
    struct pdfin *d = j->d;
    const struct obj *an = pd_get(d, j->page.dict, "Annots");
    j->listed = true, j->stale = field_makes_look(d);
    int n = an->t == O_ARR ? an->n : 0;
    if (!n || !(j->notes = calloc(n, sizeof(*j->notes)))) return;
    for (int i = 0; i < n; i++) j->notes[i].num = an->a[i].t == O_REF ? an->a[i].ref : 0, j->notes[i].at = i;
    for (int i = 0; i < n && !d->stop; i++) {
        struct nplace p = j->notes[i];
        if (d->work.all > 1500000) forget(j);
        const struct obj *a = p.num ? pd_load(d, p.num) : pd_at(d, pd_get(d, j->page.dict, "Annots"), i);
        int fl = pd_int(pd_get(d, a, "F"), 0);
        const char *kind = pd_name(pd_get(d, a, "Subtype"));
        float r[4], o[4];
        if (fl & 2 || (fl & 32 && !(j->what & PR_PRINT)) || (j->what & PR_PRINT && !(fl & 4)) || !strcmp(kind, "Popup"))
            continue;
        if (j->what & PR_NOFORMS && !strcmp(kind, "Widget")) continue;
        if (j->what & PR_FEW &&
            (!strcmp(kind, "Link") || !strcmp(kind, "Text") || !strcmp(kind, "FileAttachment") ||
                !strcmp(kind, "Sound")))
            continue;
        if (pd_floats(d, pd_get(d, a, "Rect"), r, 4) < 4) continue;
        mat_box(j->base, (float[]){ MIN(r[0], r[2]), MIN(r[1], r[3]), MAX(r[0], r[2]), MAX(r[1], r[3]) }, o);
        float far = 12 * mat_scale(j->base);  // borders and the like
        p.y0 = clampf(o[1] - far, 0, 1e9f), p.y1 = clampf(o[3] + far, 0, 1e9f) + 1;
        static const char *const FREE[] = { "InkList", "Vertices", "L", "QuadPoints" };  // these may lie anywhere
        for (int k = 0; k < 4; k++)
            if (strcmp(kind, "Link") && pd_get(d, a, "AP")->t != O_DICT && pd_get(d, a, FREE[k])->t == O_ARR)
                p.y0 = 0, p.y1 = INT_MAX;
        if (fl & 16) p.y0 -= (o[2] - o[0]), p.y1 += o[2] - o[0];
        j->notes[j->nnotes++] = p;
    }
}

static void notes(struct prjob *j) {
    struct pdfin *d = j->d;
    fresh(j, j->base, clip_make(0, j->y0, j->w, j->y1, NULL));
    if (!j->listed) notes_list(j);
    for (int i = 0; i < j->nnotes && !d->stop; i++) {
        const struct nplace *p = &j->notes[i];
        if (p->y1 <= j->y0 || p->y0 >= j->y1) continue;
        if (d->work.all > 1500000) forget(j);
        const struct obj *a = p->num ? pd_load(d, p->num) : pd_at(d, pd_get(d, j->page.dict, "Annots"), p->at);
        const char *kind = pd_name(pd_get(d, a, "Subtype"));
        if (!pd_shown(d, pd_raw(a, "OC"))) continue;
        float r[4], b[4], m[6] = { 1, 0, 0, 1, 0, 0 }, q[4];
        const struct obj *ap = pd_get(d, pd_get(d, a, "AP"), "N");
        if (ap->t == O_DICT) {
            const struct obj *as = pd_get(d, a, "AS");
            ap = as->t == O_NAME ? pd_get(d, ap, as->s) : &pd_nil;
        }
        pd_floats(d, pd_get(d, a, "Rect"), r, 4);
        if (r[0] > r[2]) q[0] = r[0], r[0] = r[2], r[2] = q[0];
        if (r[1] > r[3]) q[0] = r[1], r[1] = r[3], r[3] = q[0];
        const char *ft = j->stale && !strcmp(kind, "Widget") ? pd_name(pd_up(d, a, "FT")) : "";
        if (ap->t != O_STREAM || !strcmp(ft, "Tx") || !strcmp(ft, "Ch")) {
            struct change *c = note_look(d, a, 0);
            if (c) push(j), form(j, &c->o, &pd_nil, NULL), pop(j);
            change_free(c);
            continue;
        }
        if (!strcmp(kind, "Link")) {  // the frame is there all the same
            struct change *c = note_look(d, a, 0);
            if (c) push(j), form(j, &c->o, &pd_nil, NULL), pop(j);
            change_free(c);
        }
        if (pd_floats(d, pd_get(d, ap, "BBox"), b, 4) < 4) continue;
        pd_floats(d, pd_get(d, ap, "Matrix"), m, 6);
        mat_box(m, b, q);
        if (q[2] - q[0] <= 0 || q[3] - q[1] <= 0) continue;
        float sx = (r[2] - r[0]) / (q[2] - q[0]), sy = (r[3] - r[1]) / (q[3] - q[1]);
        if (!(sx > 0) || !(sy > 0)) continue;
        float t[6] = { sx, 0, 0, sy, r[0] - q[0] * sx, r[1] - q[1] * sy };
        if (pd_int(pd_get(d, a, "F"), 0) & 16 && j->turn) {  // stays upright, the upper left corner stays where it is
            static const float C[4] = { 1, 0, -1, 0 }, S[4] = { 0, 1, 0, -1 };
            float cs = C[j->turn / 90], sn = S[j->turn / 90];
            mat_mul(t, t, (float[]){ cs, sn, -sn, cs, r[0] - r[0] * cs + r[3] * sn, r[3] - r[0] * sn - r[3] * cs });
        }
        push(j);
        if (!strcmp(kind, "Highlight") && !pd_get(d, ap, "Group")->n) j->g->blend = B_MULTIPLY;
        form(j, ap, j->page.res, t);
        pop(j);
    }
}

struct prjob *pr_begin(struct pdfin *d, int page, double scale, int turn, unsigned what, const struct prhook *hook) {
    struct prjob *j = calloc(1, sizeof(*j));
    if (!j) abort();
    j->d = d, j->what = what, j->hook = hook;
    d->tick++;
    pd_page(d, page, &j->page);
    const struct pdpage *p = &j->page;
    turn = ((p->turn + turn) % 360 + 360) % 360;
    float w = p->x1 - p->x0, h = p->y1 - p->y0,
          k = clampf(pd_num(pd_get(d, p->dict, "UserUnit"), 1), .01f, 1000) * scale;
    bool side = turn % 180;
    j->turn = turn;
    j->w = MAX(1, (int)lrintf((side ? h : w) * k)), j->h = MAX(1, (int)lrintf((side ? w : h) * k));
    float sx = (side ? j->h : j->w) / w, sy = (side ? j->w : j->h) / h;  // whole pixels
    float m[6] = { sx, 0, 0, -sy, -p->x0 * sx, p->y1 * sy };
    float W = w * sx, H = h * sy;
    static const float T[4][4] = { { 1, 0, 0, 1 }, { 0, 1, -1, 0 }, { -1, 0, 0, -1 }, { 0, -1, 1, 0 } };
    int q = turn / 90;
    mat_mul(j->base, m,
        (float[]){ T[q][0], T[q][1], T[q][2], T[q][3],
            q == 1       ? H
                : q == 2 ? W
                         : 0,
            q == 2       ? H
                : q == 3 ? W
                         : 0 });
    j->cx1 = j->w;
    return j;
}

void pr_only(struct prjob *j, int x0, int x1) { j->cx0 = CLAMP(x0, 0, j->w), j->cx1 = CLAMP(x1, j->cx0, j->w); }

int pr_w(const struct prjob *j) { return j->w; }
int pr_h(const struct prjob *j) { return j->h; }
void pr_matrix(const struct prjob *j, float *m) { memcpy(m, j->base, sizeof(j->base)); }

void pr_rows(struct prjob *j, int y, int rows, u32 *px, int stride) {
    struct pdfin *d = j->d;
    static const float ONE[6] = { 1, 0, 0, 1, 0, 0 };
    if (d->work.all > 1500000) forget(j);
    pf_trim(d);
    d->tick++;
    int wide = MAX(j->cx1 - j->cx0, 1);
    struct layer l = { px, j->cx0, y, wide, rows, NULL, true, true };
    u32 *own = NULL;
    if (px && stride != wide) {
        l.px = own = malloc((size_t)wide * rows * 4);
        if (!own) abort();
    }
    if (l.px)
        for (size_t i = 0; i < (size_t)wide * rows; i++) l.px[i] = j->what & PR_CLEAR ? 0 : 0xFFFFFFFF;
    else j->what |= PR_BLANK;
    j->to = &l, j->y0 = y, j->y1 = y + rows, j->op = 0, j->left = 20000000;
    room(j, j->w);
    j->g = calloc(1, sizeof(*j->g));
    if (!j->g) abort();
    fresh(j, j->base, clip_make(j->cx0, y, j->cx1, y + rows, NULL));
    memcpy(j->home, j->base, sizeof(j->home));
    memcpy(j->tm, ONE, sizeof(ONE)), memcpy(j->lm, ONE, sizeof(ONE));
    j->marks = j->hidden = j->fixed = j->want = 0;
    j->top = true;
    run(j, pr_contents(d, j->page.dict), j->page.res);
    j->top = false, j->marks = j->hidden = 0;
    if (j->what & PR_NOTES) notes(j);
    clip_drop(j->g->clip), sm_drop(j->g->sm);
    free(j->g), j->g = NULL;
    if (own) {
        for (int r = 0; r < rows; r++) memcpy(px + (size_t)r * stride, own + (size_t)r * wide, (size_t)wide * 4);
        free(own);
    }
    for (struct pcursor **p = &d->cursors; *p;)  // pictures that end above are done
        if ((*p)->y1 <= y + rows) {
            struct pcursor *t = *p;
            *p = t->next, t->num = 0;
            pic_done(d, t, 1 << 30);
        } else p = &(*p)->next;
}

void pr_end(struct prjob *j) {
    if (!j) return;
    pd_cursors_free(j->d);
    for (struct gs *g = j->spare, *n; g; g = n) n = g->up, free(g);
    sh_free(&j->sh), pp_free(&j->path), pp_free(&j->letters);
    mem_free(&j->keep);
    free(j->mix), free(j->row), free(j->notes), free(j);
}
