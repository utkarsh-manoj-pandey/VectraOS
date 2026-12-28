// SPDX-License-Identifier: GPL-3.0-or-later
// The engine of Vectra Image Studio: from the file to the finished picture, see studio.h. stfx.c has the colours and
// effects.
#include "studio.h"

#include <math.h>

// ---- documents ------------------------------------------------------------------------------------
struct sshare *sshare_new(void) {
    struct sshare *s = calloc(1, sizeof(*s));
    s->ref = 1;
    return s;
}

void sshare_drop(struct sshare *s) {
    if (!s || __atomic_sub_fetch(&s->ref, 1, __ATOMIC_ACQ_REL) > 0) return;
    free(s->v), free(s->b);
    image_free(s->im);
    free(s);
}

void st_fresh(struct sdoc *d) {
    *d = (struct sdoc){ .g = { .w = 1, .h = 1 },
        .l = { .amount = 1, .bx = .5f, .by = .5f, .bw = .4f },
        .frame_w = .3f,
        .frame_c = 0xFFFFFF };
}

struct sdoc *st_clone(const struct sdoc *d) {
    struct sdoc *n = malloc(sizeof(*n));
    *n = *d;
    n->o = d->no ? malloc(d->no * sizeof(*n->o)) : NULL;
    n->sp = d->nsp ? malloc(d->nsp * sizeof(*n->sp)) : NULL;
    if (d->nsp) memcpy(n->sp, d->sp, d->nsp * sizeof(*n->sp));
    for (int i = 0; i < d->no; i++) {
        n->o[i] = d->o[i];
        if (d->o[i].text) n->o[i].text = strdup(d->o[i].text);
        if (d->o[i].s) __atomic_add_fetch(&d->o[i].s->ref, 1, __ATOMIC_RELAXED);
    }
    return n;
}

void st_wipe(struct sdoc *d) {
    for (int i = 0; i < d->no; i++) free(d->o[i].text), sshare_drop(d->o[i].s);
    free(d->o), free(d->sp);
    st_fresh(d);
}

void st_free(struct sdoc *d) {
    if (d) st_wipe(d);
    free(d);
}

struct sobj *st_add(struct sdoc *d, struct sobj o) {
    d->o = realloc(d->o, (d->no + 1) * sizeof(*d->o));
    d->o[d->no] = o;
    return &d->o[d->no++];
}

void st_drop(struct sdoc *d, int i) {
    if (i < 0 || i >= d->no) return;
    free(d->o[i].text), sshare_drop(d->o[i].s);
    memmove(d->o + i, d->o + i + 1, (--d->no - i) * sizeof(*d->o));
}

bool st_same_look(const struct slook *a, const struct slook *b) {  // field by field: there may be gaps between them
#define F(x) \
    if (memcmp(&a->x, &b->x, sizeof(a->x))) return false;
    if (a->expo != b->expo || a->contrast != b->contrast || a->high != b->high || a->shadow != b->shadow ||
        a->white != b->white || a->black != b->black || a->warm != b->warm || a->tint != b->tint ||
        a->vibrance != b->vibrance || a->satur != b->satur || a->fade != b->fade || a->preset != b->preset ||
        a->amount != b->amount || a->clarity != b->clarity || a->haze != b->haze || a->sharp != b->sharp ||
        a->noise != b->noise || a->vignette != b->vignette || a->grain != b->grain || a->fx != b->fx ||
        a->fx_a != b->fx_a || a->fx_b != b->fx_b || a->blur != b->blur || a->blur_a != b->blur_a ||
        a->glow != b->glow || a->key != b->key || a->key_c != b->key_c || a->key_a != b->key_a ||
        a->key_soft != b->key_soft || a->bx != b->bx || a->by != b->by || a->bw != b->bw || a->bturn != b->bturn)
        return false;
    F(fx_c)
    for (int i = 0; i < HUES * 3; i++)
        if (a->mix[i / 3][i % 3] != b->mix[i / 3][i % 3]) return false;
    for (int i = 0; i < 4; i++)
        if (a->tone[i] != b->tone[i]) return false;
    for (int i = 0; i < 4; i++) {
        if (a->curve[i].n != b->curve[i].n) return false;
        for (int k = 0; k < a->curve[i].n; k++)
            if (a->curve[i].x[k] != b->curve[i].x[k] || a->curve[i].y[k] != b->curve[i].y[k]) return false;
    }
#undef F
    return true;
}

// ---- opening --------------------------------------------------------------------------------------
struct rows {  // of the file, k x k pixels made one
    struct pixin *j;
    const struct image *m;
    int k, w, h, y;
    u32 *in;
    u32 *sum;
};

static void rows_close(struct rows *r) {
    pixin_close(r->j);
    free(r->in), free(r->sum);
    *r = (struct rows){ 0 };
}

static bool rows_open(struct rows *r, const struct ssrc *s, int k) {
    *r = (struct rows){ .k = MAX(k, 1), .m = s->whole };
    int w = s->rw, h = s->rh;
    if (!r->m) {
        int small = r->k >= 8 ? 8 : r->k >= 4 ? 4 : r->k >= 2 ? 2 : 1;
        r->j = pixin_open(s->data, s->n, small);
        if (!r->j) return false;
        if (pixin_w(r->j) < w) r->k = MAX(1, r->k / (small)), w = pixin_w(r->j), h = pixin_h(r->j);
    }
    r->w = MAX(1, w / r->k), r->h = MAX(1, h / r->k);
    r->in = malloc((size_t)(w + 8) * 4);
    r->sum = r->k > 1 ? malloc((size_t)r->w * 16) : NULL;
    if (!r->in || (r->k > 1 && !r->sum)) return rows_close(r), false;
    return true;
}

static void rows_one(struct rows *r, int y, u32 *o) {  // a row of the file
    if (r->m) memcpy(o, r->m->px + (size_t)MIN(y, r->m->h - 1) * r->m->w, (size_t)r->m->w * 4);
    else pixin_row(r->j, o);  // a file that ends too early: the last row again
}

static bool rows_next(struct rows *r, u32 *o) {
    if (r->y >= r->h) return false;
    if (r->k == 1) rows_one(r, r->y, r->in), memcpy(o, r->in, (size_t)r->w * 4);
    else {
        int k = r->k, n = k * k;
        memset(r->sum, 0, (size_t)r->w * 16);
        for (int i = 0; i < k; i++) {
            rows_one(r, r->y * k + i, r->in);
            const u32 *p = r->in;
            for (int x = 0; x < r->w; x++) {
                u32 *q = r->sum + x * 4;
                for (int j = 0; j < k; j++, p++)
                    q[0] += *p & 255, q[1] += *p >> 8 & 255, q[2] += *p >> 16 & 255, q[3] += *p >> 24;
            }
        }
        for (int x = 0; x < r->w; x++) {
            const u32 *q = r->sum + x * 4;
            o[x] = ((q[3] + n / 2) / n) << 24 | ((q[2] + n / 2) / n) << 16 | ((q[1] + n / 2) / n) << 8 |
                (q[0] + n / 2) / n;
        }
    }
    r->y++;
    return true;
}

bool st_open(struct ssrc *s, const void *data, size_t n, char *err, int en) {
    *s = (struct ssrc){ .data = data, .n = n, .hold = 1 };
    struct pixin *j = pixin_open(data, n, 1);
    if (j) {
        s->rw = pixin_w(j), s->rh = pixin_h(j), s->hold = pixin_turn(j);
        pixin_close(j);
        if (s->hold < 1 || s->hold > 8) s->hold = 1;
    } else {
        int w, h;
        s->whole = image_decode_most(data, n, 14e6f, &w, &h);
        if (!s->whole) return snprintf(err, en, "This is no picture that can be read here."), false;
        s->rw = s->whole->w, s->rh = s->whole->h;
        s->less = s->rw < w - 1;
    }
    s->w = s->hold > 4 ? s->rh : s->rw, s->h = s->hold > 4 ? s->rw : s->rh;
    if (s->whole && (double)s->rw * s->rh < 1.7e6) {  // small enough as it is
        s->proxy = s->whole, s->pk = 1;
        return true;
    }
    double most = 1.7e6;
    int k = 1;
    while ((double)(s->rw / k) * (s->rh / k) > most * 2) k++;
    struct rows r;
    if (!rows_open(&r, s, k))
        return snprintf(err, en, "This picture is damaged, or there is not enough memory."), st_close(s), false;
    float f = MIN(1, sqrtf(most / ((double)r.w * r.h)));
    int w = MAX(1, lroundf(r.w * f)), h = MAX(1, lroundf(r.h * f));
    s->proxy = image_rows(r.w, r.h, w, h, (bool (*)(void *, u32 *))rows_next, &r);
    rows_close(&r);
    if (!s->proxy) return snprintf(err, en, "There is not enough memory for this picture."), st_close(s), false;
    s->pk = (float)s->proxy->w / s->rw;
    return true;
}

void st_close(struct ssrc *s) {
    if (s->proxy != s->whole) image_free(s->proxy);
    image_free(s->whole);
    image_free(s->healed);
    *s = (struct ssrc){ 0 };
}

// ---- places ---------------------------------------------------------------------------------------
void st_canvas(const struct ssrc *s, const struct sgeo *g, float *w, float *h) {
    *w = g->turn & 1 ? s->h : s->w, *h = g->turn & 1 ? s->w : s->h;
}

void st_size(const struct ssrc *s, const struct sgeo *g, int *w, int *h) {
    float a, b;
    st_canvas(s, g, &a, &b);
    *w = MAX(1, lroundf(a * g->w)), *h = MAX(1, lroundf(b * g->h));
}

void st_out(const struct ssrc *s, const struct sdoc *d, int *w, int *h) {
    st_size(s, &d->g, w, h);
    if (d->out_w > 0) {
        float f = (float)d->out_w / *w;
        *h = MAX(1, d->out_h > 0 ? d->out_h : lroundf(*h * f)), *w = d->out_w;
    }
}

struct map {  // from a pixel of the result to the file
    float tw, th, ox, oy, k, n, zoom, co, si, px, py, lens;
    int turn, hold, w, h;  // w, h: upright
    bool fx, fy, affine;
    float a[6];  // x' = a0 + a1 x + a2 y, y' = a3 + a4 x + a5 y
    float to;    // pixels of what is read for one of the file
};

static void bend(const struct map *m, float *x, float *y) {  // the free turn, slanted walls and lenses; -1..1
    float u = *x * m->zoom, v = *y * m->zoom, a = u * m->co + v * m->si, b = -u * m->si + v * m->co,
          q = 1 + m->px * a * .45f + m->py * b * .45f;
    if (q < .2f) q = .2f;
    a /= q, b /= q;
    float s = 1 + m->lens * .22f * (a * a + b * b);
    *x = a * s, *y = b * s;
}

static void upright(const struct map *m, float X, float Y, float *ox, float *oy) {
    float x = m->ox + X
    / m->k - m->tw / 2, y = m->oy + Y / m->k - m->th / 2;
    if (m->zoom != 1 || m->co != 1 || m->px || m->py || m->lens) {
        x *= m->n, y *= m->n;
        bend(m, &x, &y);
        x /= m->n, y /= m->n;
    }
    x += m->tw / 2, y += m->th / 2;
    switch (m->turn) {
    case 0: *ox = x, *oy = y; break;
    case 1: *ox = y, *oy = m->tw - x; break;
    case 2: *ox = m->tw - x, *oy = m->th - y; break;
    default: *ox = m->th - y, *oy = x; break;
    }
    if (m->fx) *ox = m->w - *ox;
    if (m->fy) *oy = m->h - *oy;
}

static void held(
    int hold, float w, float h, float *x, float *y) {  // from the upright picture to how it lies in the file
    float a = *x, b = *y;
    switch (hold) {
    case 2: *x = w - a; break;
    case 3: *x = w - a, *y = h - b; break;
    case 4: *y = h - b; break;
    case 5: *x = b, *y = a; break;
    case 6: *x = b, *y = w - a; break;
    case 7: *x = h - b, *y = w - a; break;
    case 8: *x = h - b, *y = a; break;
    }
}

static void place(const struct map *m, float X, float Y, float *x, float *y) {
    if (m->affine) {
        *x = m->a[0] + m->a[1] * X
        +m->a[2] * Y, *y = m->a[3] + m->a[4] * X
        +m->a[5] * Y;
        return;
    }
    upright(m, X, Y, x, y);
    held(m->hold, m->w, m->h, x, y);
    *x *= m->to, *y *= m->to;
}

static struct map map_of(const struct ssrc *s, const struct sgeo *g, float k, float to) {
    struct map m = { .k = k,
        .turn = g->turn & 3,
        .hold = s->hold,
        .w = s->w,
        .h = s->h,
        .fx = g->fx,
        .fy = g->fy,
        .zoom = 1,
        .co = 1,
        .to = to };
    st_canvas(s, g, &m.tw, &m.th);
    m.ox = g->x * m.tw, m.oy = g->y * m.th, m.n = 2 / MAX(m.tw, m.th);
    if (g->angle || g->px || g->py || g->lens) {
        m.co = cosf(g->angle / 57.29578f), m.si = sinf(g->angle / 57.29578f), m.px = g->px, m.py = g->py,
        m.lens = g->lens;
        float lo = .15f, hi = 1, ex = m.tw * m.n / 2, ey = m.th * m.n / 2;
        for (int i = 0; i < 24; i++) {  // so large that no corner stays empty
            m.zoom = i ? (lo + hi) / 2 : 1;
            bool in = true;
            for (int j = 0; j < 32 && in; j++) {
                float t = (j % 8) / 4.f - 1,
                      x = j / 8 == 0 ? t * ex
                    : j / 8 == 1     ? ex
                    : j / 8 == 2     ? -t * ex
                                     : -ex,
                      y = j / 8 == 0 ? -ey
                    : j / 8 == 1     ? t * ey
                    : j / 8 == 2     ? ey
                                     : -t * ey;
                bend(&m, &x, &y);
                in = fabsf(x) <= ex * 1.0005f && fabsf(y) <= ey * 1.0005f;
            }
            if (in && !i) break;
            if (in) lo = m.zoom;
            else hi = m.zoom;
        }
        if (m.zoom != 1) m.zoom = lo;
    }
    if (!m.px && !m.py && !m.lens) {
        float x0, y0, x1, y1, x2, y2;
        place(&m, 0, 0, &x0, &y0), place(&m, 1024, 0, &x1, &y1), place(&m, 0, 1024, &x2, &y2);
        m.a[0] = x0, m.a[1] = (x1 - x0) / 1024, m.a[2] = (x2 - x0) / 1024, m.a[3] = y0, m.a[4] = (y1 - y0) / 1024,
        m.a[5] = (y2 - y0) / 1024;
        m.affine = true;
    }
    return m;
}

void st_back(const struct ssrc *s, const struct sgeo *g, float x, float y, float *ox, float *oy) {
    struct map m = map_of(s, g, 1, 1);
    upright(&m, x, y, ox, oy);
}

u32 st_color(const struct ssrc *s, float x, float y) {
    held(s->hold, s->w, s->h, &x, &y);
    int i = CLAMP((int)(x * s->pk), 0, s->proxy->w - 1), j = CLAMP((int)(y * s->pk), 0, s->proxy->h - 1);
    return s->proxy->px[(size_t)j * s->proxy->w + i];
}

void st_heal(const struct ssrc *s, struct spot *p) {
    float best = 1e30f;
    u32 rim[16], in[8];
    for (int i = 0; i < 16; i++)
        rim[i] = st_color(s, p->x + cosf(i * .3927f) * p->r * 1.15f, p->y + sinf(i * .3927f) * p->r * 1.15f);
    for (int i = 0; i < 8; i++)
        in[i] = st_color(s, p->x + cosf(i * .7854f) * p->r * .5f, p->y + sinf(i * .7854f) * p->r * .5f);
    p->dx = p->r * 2.4f, p->dy = 0;
    for (int e = 0; e < 4; e++)
        for (int a = 0; a < 16; a++) {
            float d = p->r * (2.2f + e * .7f), dx = cosf(a * .3927f) * d, dy = sinf(a * .3927f) * d, x = p->x + dx,
                  y = p->y + dy, sum = e * 40, like = 0;
            if (x - p->r < 0 || y - p->r < 0 || x + p->r > s->w || y + p->r > s->h) continue;
            for (int i = 0; i < 24; i++) {  // the rim shall be the same, the inside smooth and not like the spot
                u32 c = i < 16 ? st_color(s, x + cosf(i * .3927f) * p->r * 1.15f, y + sinf(i * .3927f) * p->r * 1.15f)
                               : st_color(s, x + cosf(i * .7854f) * p->r * .5f, y + sinf(i * .7854f) * p->r * .5f),
                    o = i < 16 ? rim[i] : rim[(i - 16) * 2];
                float k = 0, q = 0;
                for (int z = 0; z < 24; z += 8) {
                    float v = (float)(c >> z & 255) - (float)(o >> z & 255),
                          w = i < 16 ? 0 : (float)(c >> z & 255) - (float)(in[i - 16] >> z & 255);
                    k += v * v, q += w * w;
                }
                sum += i < 16 ? k : k * .8f, like += i < 16 ? 0 : q;
            }
            sum -= MIN(like, sum) * .1f;
            if (sum < best) best = sum, p->dx = dx, p->dy = dy;
        }
}

// ---- spots ----------------------------------------------------------------------------------------
struct patch {
    int x, y, w, h;
    u32 *px;  // what goes over the picture there
};

struct boxed {
    int x, y, w, h;
    u32 *px;
};

static u32 at_box(const struct boxed *b, float x, float y) {
    int i = CLAMP((int)floorf(x) - b->x, 0, b->w - 1), k = CLAMP((int)floorf(y) - b->y, 0, b->h - 1);
    return b->px[(size_t)k * b->w + i];
}

// all in pixels of the rows that are read; from: the picture, or NULL: read it once more
static struct patch *patches(const struct sdoc *d, const struct ssrc *s, const struct image *from, int k, float to) {
    int n = d->nsp;
    struct boxed *b = calloc(n * 2, sizeof(*b));
    struct patch *o = calloc(n, sizeof(*o));
    int W = from ? from->w : 0, H = from ? from->h : 0, last = 0;
    struct rows r = { 0 };
    if (!from) {
        if (!rows_open(&r, s, k)) return free(b), o;
        W = r.w, H = r.h;
    }
    for (int i = 0; i < n; i++) {
        const struct spot *p = &d->sp[i];
        for (int e = 0; e < 2; e++) {
            float x = p->x + (e ? p->dx : 0), y = p->y + (e ? p->dy : 0), q = p->r * 1.35f * to + 2;
            held(s->hold, s->w, s->h, &x, &y);
            x *= to, y *= to;
            struct boxed *c = &b[i * 2 + e];
            c->x = CLAMP((int)(x - q), 0, W - 1), c->y = CLAMP((int)(y - q), 0, H - 1);
            c->w = CLAMP((int)(x + q) + 1, c->x + 1, W) - c->x, c->h = CLAMP((int)(y + q) + 1, c->y + 1, H) - c->y;
            c->px = calloc((size_t)c->w * c->h, 4);
            last = MAX(last, c->y + c->h);
        }
    }
    u32 *row = from ? NULL : malloc((size_t)(W + 8) * 4);
    for (int y = 0; y < last; y++) {
        const u32 *q = from ? from->px + (size_t)y * W : row;
        if (!from && !rows_next(&r, row)) break;
        for (int i = 0; i < n * 2; i++)
            if (y >= b[i].y && y < b[i].y + b[i].h && b[i].px)
                memcpy(b[i].px + (size_t)(y - b[i].y) * b[i].w, q + b[i].x, (size_t)b[i].w * 4);
    }
    free(row);
    rows_close(&r);
    for (int i = 0; i < n; i++) {
        const struct spot *p = &d->sp[i];
        const struct boxed *t = &b[i * 2], *f = t + 1;
        float cx = p->x, cy = p->y, sx = p->x + p->dx, sy = p->y + p->dy, q = MAX(p->r * to, .8f), diff[24][3], rx[24],
              ry[24];
        held(s->hold, s->w, s->h, &cx, &cy), held(s->hold, s->w, s->h, &sx, &sy);
        cx *= to, cy *= to, sx *= to, sy *= to;
        for (int j = 0; j < 24; j++) {  // by how much both places differ all around it
            rx[j] = cosf(j * .2618f) * q * 1.12f, ry[j] = sinf(j * .2618f) * q * 1.12f;
            u32 a = at_box(t, cx + rx[j], cy + ry[j]), c = at_box(f, sx + rx[j], sy + ry[j]);
            for (int z = 0; z < 3; z++) diff[j][z] = (float)(a >> (z * 8) & 255) - (float)(c >> (z * 8) & 255);
        }
        struct patch *e = &o[i];
        *e = (struct patch){ t->x, t->y, t->w, t->h, calloc((size_t)t->w * t->h, 4) };
        for (int y = 0; e->px && y < e->h; y++)
            for (int x = 0; x < e->w; x++) {
                float dx = e->x + x + .5f - cx, dy = e->y + y + .5f - cy, r2 = sqrtf(dx * dx + dy * dy), all = 0,
                      add[3] = { 0 };
                if (r2 > q) continue;
                for (int j = 0; j < 24; j++) {
                    float g = 1 / ((dx - rx[j]) * (dx - rx[j]) + (dy - ry[j]) * (dy - ry[j]) + .5f);
                    all += g;
                    for (int z = 0; z < 3; z++) add[z] += diff[j][z] * g;
                }
                u32 c = at_box(f, sx + dx, sy + dy), v = 0xFF000000;
                for (int z = 0; z < 3; z++)
                    v |= (u32)CLAMP((int)((c >> (z * 8) & 255) + add[z] / all + .5f), 0, 255) << (z * 8);
                float a = clampf((q - r2) / MAX(1, q * .18f), 0, 1);
                e->px[(size_t)y * e->w + x] = scale8(v, a * 255);
            }
    }
    for (int i = 0; i < n * 2; i++) free(b[i].px);
    free(b);
    return o;
}

static void patches_free(struct patch *p, int n) {
    for (int i = 0; p && i < n; i++) free(p[i].px);
    free(p);
}

static void patch_row(const struct patch *p, int n, int y, u32 *row) {
    for (int i = 0; i < n; i++) {
        if (y < p[i].y || y >= p[i].y + p[i].h || !p[i].px) continue;
        const u32 *q = p[i].px + (size_t)(y - p[i].y) * p[i].w;
        for (int x = 0; x < p[i].w; x++)
            if (q[x]) row[p[i].x + x] = over(row[p[i].x + x], q[x]);
    }
}

static const struct image *healed(const struct sdoc *d, struct ssrc *s) {
    if (!d->nsp) return s->proxy;
    u32 h = hash_bytes(d->sp, d->nsp * sizeof(*d->sp), 7) | 1;
    if (s->healed && s->healed_of == h) return s->healed;
    image_free(s->healed);
    s->healed = pix_copy(s->proxy), s->healed_of = h;
    if (!s->healed) return s->proxy;
    struct patch *p = patches(d, s, s->proxy, 1, s->pk);
    for (int y = 0; y < s->healed->h; y++) patch_row(p, d->nsp, y, s->healed->px + (size_t)y * s->healed->w);
    patches_free(p, d->nsp);
    return s->healed;
}

// ---- taking pixels --------------------------------------------------------------------------------
struct store {  // of some rows only the parts that are needed
    int y, n;
    int *lo, *hi;
    size_t *at;
    u32 *px;
};

static void store_free(struct store *s) {
    free(s->lo), free(s->hi), free(s->at), free(s->px);
    *s = (struct store){ 0 };
}

struct maker {  // one picture that is being made
    const struct sdoc *d;
    struct ssrc *s;
    struct map m;
    struct where at;
    struct cube *cube;
    int read;  // how many pixels of the file are made one; 0: from the proxy
    struct rows r;
    struct store have;
    struct patch *patch;
    volatile bool *stop;
};

static inline u32 blend4(u32 a, u32 b, u32 t) {
    u32 rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF,
        ag = ((a >> 8 & 0xFF00FF) * (256 - t) + (b >> 8 & 0xFF00FF) * t) & 0xFF00FF00;
    return rb | ag;
}

static void widen(struct store *s, int y, int x, int W) {
    y -= s->y;
    if (y < 0 || y >= s->n) return;
    int a = MAX(x - 3, 0), b = MIN(x + 4, W);
    if (a < b) s->lo[y] = MIN(s->lo[y], a), s->hi[y] = MAX(s->hi[y], b);
}

static bool fetch(struct maker *k, int x0, int y0, int x1, int y1) {  // everything that this part of the result needs
    float lo = 1e9f, hi = -1e9f;
    int W = k->r.w, H = k->r.h, step = 8, nx = (x1 - x0 + step - 1) / step + 1, ny = k->m.affine ? 0 : 1;
    (void)ny;
    for (int j = 0; j <= 16; j++)
        for (int i = 0; i <= 16; i++) {
            float x, y;
            place(&k->m, x0 + (x1 - x0) * i / 16.f, y0 + (y1 - y0) * j / 16.f, &x, &y);
            lo = MIN(lo, y), hi = MAX(hi, y);
        }
    int a = CLAMP((int)floorf(lo) - 4, 0, H - 1), b = CLAMP((int)ceilf(hi) + 5, a + 1, H);
    struct store s = { .y = a, .n = b - a };
    s.lo = malloc(s.n * sizeof(int)), s.hi = calloc(s.n, sizeof(int)), s.at = malloc((s.n + 1) * sizeof(size_t));
    for (int i = 0; i < s.n; i++) s.lo[i] = W;
    for (int y = y0; y <= y1;
        y += y == y1 ? 1 : MIN(4, y1 - y)) {  // along some rows of the result, and across the gaps
        float px = 0, py = 0;
        for (int i = 0; i < nx; i++) {
            float x, v;
            place(&k->m, MIN(x0 + i * step, x1), y, &x, &v);
            if (i) {
                int n = 1 + MAX(fabsf(v - py), fabsf(x - px) / 3);
                n = MIN(n, 4000);
                for (int j = 0; j <= n; j++) {
                    float t = (float)j / n, qx = px + (x - px) * t, qy = py + (v - py) * t;
                    for (int e = -3; e <= 3; e++) widen(&s, (int)floorf(qy) + e, (int)floorf(qx), W);
                }
            }
            px = x, py = v;
        }
    }
    size_t all = 0;
    for (int i = 0; i < s.n; i++) {
        if (s.hi[i] <= s.lo[i]) s.lo[i] = s.hi[i] = 0;
        // neighbouring rows of the result are up to four rows away from each other
        s.at[i] = all, all += s.hi[i] - s.lo[i];
    }
    s.at[s.n] = all;
    s.px = malloc(all * 4 + 4);
    u32 *row = malloc((size_t)(W + 8) * 4);
    bool ok = s.px && row;
    int from = a;  // the first row that is not there yet
    struct store *h = &k->have;
    for (int i = 0; ok && i < s.n && s.y + i < k->r.y; i++) {
        int o = s.y + i - h->y, w = s.hi[i] - s.lo[i];
        if (w &&
            (o < 0 || o >= h->n || h->lo[o] > s.lo[i] || h->hi[o] < s.hi[i])) {  // gone already: from the beginning
            rows_close(&k->r);
            ok = rows_open(&k->r, k->s, k->read);
            from = a;
            break;
        }
        if (w) memcpy(s.px + s.at[i], h->px + h->at[o] + (s.lo[i] - h->lo[o]), (size_t)w * 4);
        from = s.y + i + 1;
    }
    store_free(h);
    while (ok && k->r.y < b) {
        int y = k->r.y;
        if (k->stop && *k->stop) ok = false;
        else if (!rows_next(&k->r, row)) break;
        else if (y >= from && y >= a) {
            if (k->patch) patch_row(k->patch, k->d->nsp, y, row);
            int i = y - s.y;
            memcpy(s.px + s.at[i], row + s.lo[i], (size_t)(s.hi[i] - s.lo[i]) * 4);
        }
    }
    free(row);
    *h = s;
    return ok;
}

static inline u32 stored(const struct store *s, int x, int y) {
    y = CLAMP(y - s->y, 0, s->n - 1);
    int w = s->hi[y] - s->lo[y];
    if (w <= 0) return 0;
    return s->px[s->at[y] + CLAMP(x - s->lo[y], 0, w - 1)];
}

static struct image *taken(struct maker *k, int x0, int y0, int x1, int y1) {
    const struct image *m = k->read ? NULL : healed(k->d, k->s);
    if (!m && !fetch(k, x0, y0, x1, y1)) return NULL;
    struct image *o = image_new(x1 - x0, y1 - y0);
    if (!o) return NULL;
    int W = m ? m->w : k->r.w, H = m ? m->h : k->r.h;
    const struct map *q = &k->m;
    bool same = q->affine && fabsf(q->a[1] - 1) < 1e-5f && fabsf(q->a[5] - 1) < 1e-5f && fabsf(q->a[2]) < 1e-6f &&
        fabsf(q->a[4]) < 1e-6f && fabsf(q->a[0] - roundf(q->a[0])) < .02f && fabsf(q->a[3] - roundf(q->a[3])) < .02f;
    for (int y = y0; y < y1; y++) {
        u32 *p = o->px + (size_t)(y - y0) * o->w;
        for (int x = x0; x < x1; x++, p++) {
            float u, v;
            place(q, x + .5f, y + .5f, &u, &v);
            if (u < -.01f || v < -.01f || u > W + .01f || v > H + .01f) continue;
            if (same) {
                int i = CLAMP((int)floorf(u), 0, W - 1), j = CLAMP((int)floorf(v), 0, H - 1);
                *p = m ? m->px[(size_t)j * W + i] : stored(&k->have, i, j);
                continue;
            }
            u -= .5f, v -= .5f;
            int i = floorf(u), j = floorf(v), fx = (u - i) * 256, fy = (v - j) * 256, i1 = CLAMP(i + 1, 0, W - 1),
                j1 = CLAMP(j + 1, 0, H - 1);
            i = CLAMP(i, 0, W - 1), j = CLAMP(j, 0, H - 1);
            u32 a, b, c, d;
            if (m)
                a = m->px[(size_t)j * W + i], b = m->px[(size_t)j * W + i1], c = m->px[(size_t)j1 * W + i],
                d = m->px[(size_t)j1 * W + i1];
            else
                a = stored(&k->have, i, j), b = stored(&k->have, i1, j), c = stored(&k->have, i, j1),
                d = stored(&k->have, i1, j1);
            *p = blend4(blend4(a, b, fx), blend4(c, d, fx), fy);
        }
    }
    return o;
}

// ---- what lies on the picture ---------------------------------------------------------------------
static void star(float cx, float cy, float rx, float ry) {
    for (int i = 0; i < 10; i++) {
        float a = i * .6283185f - 1.5707963f, r = i & 1 ? .42f : 1;
        (i ? p_line : p_move)(cx + cosf(a) * rx * r, cy + sinf(a) * ry * r);
    }
    p_close();
}

static void heart(float x, float y, float w, float h) {
    p_move(x + w / 2, y + h);
    p_cubic(x + w * .1f, y + h * .68f, x, y + h * .5f, x, y + h * .3f);
    p_cubic(x, y + h * .02f, x + w * .36f, y - h * .1f, x + w / 2, y + h * .22f);
    p_cubic(x + w * .64f, y - h * .1f, x + w, y + h * .02f, x + w, y + h * .3f);
    p_cubic(x + w, y + h * .5f, x + w * .9f, y + h * .68f, x + w / 2, y + h);
    p_close();
}

static void bubble(float x, float y, float w, float h) {
    float r = MIN(w, h) * .22f, b = h * .8f;
    p_move(x + r, y);
    p_line(x + w - r, y), p_quad(x + w, y, x + w, y + r);
    p_line(x + w, y + b - r), p_quad(x + w, y + b, x + w - r, y + b);
    p_line(x + w * .42f, y + b), p_line(x + w * .2f, y + h), p_line(x + w * .24f, y + b);
    p_line(x + r, y + b), p_quad(x, y + b, x, y + b - r);
    p_line(x, y + r), p_quad(x, y, x + r, y);
    p_close();
}

static void outline(struct canvas *c, const struct sobj *o) {
    float x = o->x, y = o->y, w = o->w, h = o->h;
    p_begin(c);
    switch (o->kind) {
    case SO_RECT:
        if (o->round) {
            float r = MIN(fabsf(w), fabsf(h)) * .18f;
            p_move(x + r, y), p_line(x + w - r, y), p_quad(x + w, y, x + w, y + r), p_line(x + w, y + h - r),
                p_quad(x + w, y + h, x + w - r, y + h);
            p_line(x + r, y + h), p_quad(x, y + h, x, y + h - r), p_line(x, y + r), p_quad(x, y, x + r, y), p_close();
        } else p_move(x, y), p_line(x + w, y), p_line(x + w, y + h), p_line(x, y + h), p_close();
        break;
    case SO_OVAL: p_arc(x + w / 2, y + h / 2, w / 2, h / 2, 0, 6.2831853f), p_close(); break;
    case SO_STAR: star(x + w / 2, y + h / 2, w / 2, h / 2); break;
    case SO_HEART: heart(x, y, w, h); break;
    case SO_BUBBLE: bubble(x, y, w, h); break;
    }
}

static void lines_out(struct canvas *c, const struct sobj *o, struct rect r, color col, float dx, float dy) {
    float lh = line_h(o->font, o->size), y = r.y + dy;
    for (const char *s = o->text ? o->text : ""; *s;) {
        int n = strcspn(s, "\n");
        float w = text_wn(o->font, o->size, s, n),
              x = r.x + dx +
            (o->align == A_CENTER         ? (r.w - w) / 2
                    : o->align == A_RIGHT ? r.w - w
                                          : 0);
        text_n(c, o->font, o->size, x, y, s, n, col);
        y += lh;
        s += n + (s[n] != 0);
    }
}

void st_draw(struct canvas *c0, const struct sobj *o) {
    struct canvas t, *c = c0;
    struct turn tn;
    struct rect r = R(o->x, o->y, o->w, o->h);
    u32 a = (u32)(clampf(o->alpha, 0, 1) * 255) << 24, col = a | (o->col & 0xFFFFFF),
        fil = o->fill ? a | (o->fill & 0xFFFFFF) : 0, sh = (a >> 24) / 2 << 24;
    if (o->turn) t = turned(c0, &tn, r, o->turn, false, false), c = &t;
    float off = MAX(o->kind == SO_TEXT ? o->size * .05f : o->line * .5f + MAX(o->w, o->h) * .008f, 1.5f / c0->s);
    switch (o->kind) {
    case SO_TEXT:
        if (o->fill)
            round_fill(c, R(r.x - o->size * .3f, r.y - o->size * .1f, r.w + o->size * .6f, r.h + o->size * .2f),
                o->size * .18f, fil);
        if (o->shadow) lines_out(c, o, r, sh, off, off);
        if (o->edge)
            for (int i = 0; i < 12; i++)
                lines_out(c, o, r, a | (o->edge_c & 0xFFFFFF), cosf(i * .5236f) * o->size * .045f,
                    sinf(i * .5236f) * o->size * .045f);
        lines_out(c, o, r, col, 0, 0);
        break;
    case SO_RECT:
    case SO_OVAL:
    case SO_STAR:
    case SO_HEART:
    case SO_BUBBLE:
        if (o->shadow) {
            struct sobj q = *o;
            q.x += off, q.y += off;
            outline(c, &q);
            if (o->fill) p_fill(sh);
            else p_stroke(o->line, sh);
        }
        if (o->fill) outline(c, o), p_fill(fil);
        if (o->line > 0) outline(c, o), p_stroke(o->line, col);
        break;
    case SO_LINE:
    case SO_ARROW: {  // w and h go from one end to the other, also backwards
        float l = hypotf(o->w, o->h), hd = MIN(MAX(o->line * 4, 6 / c0->s), l * .5f), ux = l > 0 ? o->w / l : 1,
              uy = l > 0 ? o->h / l : 0;
        for (int e = o->shadow ? 0 : 1; e < 2; e++) {
            float d = e ? 0 : off, x0 = o->x + d, y0 = o->y + d, x1 = x0 + o->w, y1 = y0 + o->h,
                  back = o->kind == SO_ARROW ? hd * .8f : 0;
            p_begin(c0), p_move(x0, y0), p_line(x1 - ux * back, y1 - uy * back), p_stroke(o->line, e ? col : sh);
            if (!back) continue;
            p_begin(c0), p_move(x1, y1), p_line(x1 - ux * hd - uy * hd * .5f, y1 - uy * hd + ux * hd * .5f),
                p_line(x1 - ux * hd + uy * hd * .5f, y1 - uy * hd - ux * hd * .5f), p_close(), p_fill(e ? col : sh);
        }
        break;
    }
    case SO_PEN:
    case SO_MARKER: {
        if (!o->s || !o->s->n) break;
        const float *v = o->s->v;
        int n = o->s->n;
        p_begin(c);
        p_move(o->x + v[0], o->y + v[1]);
        if (n == 1) p_line(o->x + v[0] + .01f, o->y + v[1]);
        for (int i = 1; i < n - 1; i++)
            p_quad(o->x + v[i * 2], o->y + v[i * 2 + 1], o->x + (v[i * 2] + v[i * 2 + 2]) / 2,
                o->y + (v[i * 2 + 1] + v[i * 2 + 3]) / 2);
        if (n > 1) p_line(o->x + v[n * 2 - 2], o->y + v[n * 2 - 1]);
        p_stroke(o->line, o->kind == SO_MARKER ? (a >> 24) * 2 / 5 << 24 | (o->col & 0xFFFFFF) : col);
        break;
    }
    case SO_PIC:
        if (!o->s) break;
        if (!o->s->im && o->s->b) o->s->im = image_decode_most(o->s->b, o->s->n, 1.6e6f, NULL, NULL);
        if (o->s->im) draw_image(c, o->s->im, r, o->round ? MIN(r.w, r.h) * .12f : 0, clampf(o->alpha, 0, 1));
        break;
    }
}

static int obj_margin(const struct sdoc *d, float k) {
    int m = 0;
    for (int i = 0; i < d->no; i++)
        if (d->o[i].kind == SO_AREA && !d->o[i].hidden) m = MAX(m, area_margin(&d->o[i], k));
    return m;
}

static void frame_out(const struct sdoc *d, struct image *m, const struct where *a) {
    if (!d->frame) return;
    float big = MIN(a->W, a->H), w = big * (.01f + .11f * d->frame_w * d->frame_w), W = a->W, H = a->H;
    struct canvas c = image_canvas(m, 1);
    c.ox = -a->x, c.oy = -a->y;
    color col = 0xFF000000 | d->frame_c;
    switch (d->frame) {
    case SF_LINE:
    case SF_CARD: {
        float b = d->frame == SF_CARD ? w * 3.6f : w;
        fill(&c, R(0, 0, W, w), col), fill(&c, R(0, H - b, W, b), col), fill(&c, R(0, 0, w, H), col),
            fill(&c, R(W - w, 0, w, H), col);
        break;
    }
    case SF_INNER: {
        float in = big * .035f, t = MAX(1, w * .25f);
        round_line(&c, R(in, in, W - 2 * in, H - 2 * in), 0, t, col);
        break;
    }
    case SF_FILM: {
        float b = big * (.06f + .06f * d->frame_w), s = b * .8f;
        fill(&c, R(0, 0, W, b), 0xFF101010), fill(&c, R(0, H - b, W, b), 0xFF101010);
        for (float x = s * .4f; x < W; x += s * 1.35f)
            for (int e = 0; e < 2; e++)
                round_fill(&c, R(x, e ? H - b * .75f : b * .25f, s * .7f, b * .5f), b * .1f, col);
        break;
    }
    case SF_ROUND: {
        float r = big * (.02f + .3f * d->frame_w);
        for (int y = 0; y < m->h; y++)
            for (int x = 0; x < m->w; x++) {
                float X
                = a->x + x + .5f, Y = a->y + y + .5f, dx = X
                < r     ? r - X : X
                > W - r ? X
                -W + r : 0, dy = Y < r ? r - Y : Y > H - r ? Y - H + r : 0;
                if (dx <= 0 || dy <= 0) continue;
                float q = clampf(r - hypotf(dx, dy) + .5f, 0, 1);
                if (q < 1) m->px[(size_t)y * m->w + x] = scale8(m->px[(size_t)y * m->w + x], q * 255);
            }
        break;
    }
    }
}

static struct image *part(struct maker *k, int x0, int y0, int x1, int y1) {  // finished
    const struct sdoc *d = k->d;
    struct where a = k->at;
    int m1 = fx_margin(&d->l, &a), m = m1 + obj_margin(d, a.k);
    int X0 = MAX(x0 - m, 0), Y0 = MAX(y0 - m, 0), X1 = MIN(x1 + m, a.W), Y1 = MIN(y1 + m, a.H);
#define STOP (k->stop && *k->stop)
    struct image *b = taken(k, X0, Y0, X1, Y1);
    if (!b || STOP) return image_free(b), NULL;
    a.x = X0, a.y = Y0;
    fx_early(&d->l, b, &a);
    if (k->cube && !STOP) cube_run(k->cube, b);
    if (!STOP) fx_run(&d->l, b, &a);
    float tw, th;
    st_canvas(k->s, &d->g, &tw, &th);
    float ox = d->g.x * tw, oy = d->g.y * th;
    if (d->g.back)  // colour behind everything
        for (size_t i = 0; i < (size_t)b->w * b->h; i++)
            if (b->px[i] >> 24 < 255) b->px[i] = over(d->g.back | 0xFF000000, b->px[i]);
    for (int i = 0; i < d->no && !STOP; i++) {
        const struct sobj *o = &d->o[i];
        if (o->hidden) continue;
        if (o->kind == SO_AREA) {
            area_run(o, b, &a, (float[]){ (o->x - ox) * a.k - X0, (o->y - oy) * a.k - Y0, o->w * a.k, o->h * a.k });
            continue;
        }
        struct canvas c = image_canvas(b, a.k);
        c.ox = -ox - X0 / a.k, c.oy = -oy - Y0 / a.k;
        st_draw(&c, o);
    }
    if (!STOP) frame_out(d, b, &a);
    if (STOP) return image_free(b), NULL;
    if (X0 == x0 && Y0 == y0 && X1 == x1 && Y1 == y1) return b;
    // only the middle is right; it moves to the front of the same memory
    int w = x1 - x0, h = y1 - y0;
    for (int y = 0; y < h; y++)
        memmove(b->px + (size_t)y * w, b->px + (size_t)(y + y0 - Y0) * b->w + (x0 - X0), (size_t)w * 4);
    b->w = w, b->h = h;
    return b;
#undef STOP
}

static bool maker_open(struct maker *k, const struct sdoc *d, struct ssrc *s, float z, int fine,
    volatile bool *stop) {  // fine 2: always from the file
    int w, h;
    st_size(s, &d->g, &w, &h);
    *k = (struct maker){ .d = d, .s = s, .stop = stop };
    k->at = (struct where){ .W = MAX(1, lroundf(w * z)), .H = MAX(1, lroundf(h * z)), .k = z };
    if (fine && (fine > 1 || z > s->pk * 1.02f) && s->proxy != s->whole) {
        k->read = MAX(1, (int)(1 / z + .02f));
        if (!rows_open(&k->r, s, k->read)) return false;
    }
    float to = k->read ? (float)k->r.w / s->rw : s->pk;
    k->m = map_of(s, &d->g, z, to);
    if (k->read && d->nsp) k->patch = patches(d, s, NULL, k->read, to);
    k->cube = cube_make(&d->l);
    return true;
}

static void maker_close(struct maker *k) {
    rows_close(&k->r);
    store_free(&k->have);
    patches_free(k->patch, k->d->nsp);
    free(k->cube);
}

struct image *st_see(
    const struct sdoc *d, struct ssrc *s, float z, bool fine, int x0, int y0, int x1, int y1, volatile bool *stop) {
    struct maker k;
    if (!maker_open(&k, d, s, z, fine, stop)) return NULL;
    x0 = MAX(x0, 0), y0 = MAX(y0, 0), x1 = MIN(x1, k.at.W), y1 = MIN(y1, k.at.H);
    struct image *m = x1 > x0 && y1 > y0 ? part(&k, x0, y0, x1, y1) : NULL;
    maker_close(&k);
    return m;
}

// ---- the file: another size, row by row -------------------------------------------------------------
struct sized {
    int w, h, W, H;  // from, to
    int in, out;     // rows so far
    float *acc;      // smaller: what has been added up for the present row
    float have;
    u32 *ring[4];  // larger: the last four rows, wide already
    int got;
    u32 *row;
    struct pixout *o;
};

static u32 cubic(const u32 p[4], const float w[4]) {
    u32 o = 0;
    float al = 0;
    for (int s = 24; s >= 0; s -= 8) {
        float v = 0;
        for (int i = 0; i < 4; i++) v += (p[i] >> s & 255) * w[i];
        v = clampf(v + .5f, 0, s == 24 ? 255 : al);
        if (s == 24) al = (int)v;
        o |= (u32)v << s;
    }
    return o;
}

static void weights(float t, float w[4]) {  // Catmull-Rom
    float t2 = t * t, t3 = t2 * t;
    w[0] = (-t3 + 2 * t2 - t) / 2, w[1] = (3 * t3 - 5 * t2 + 2) / 2, w[2] = (-3 * t3 + 4 * t2 + t) / 2,
    w[3] = (t3 - t2) / 2;
}

static void sized_push(struct sized *z, const u32 *src) {  // a row of the finished picture; NULL: the last one again
    if (z->w == z->W && z->h == z->H) {
        if (src) po_rows(z->o, src, 1, z->W);
        return;
    }
    float kx = (float)z->w / z->W, ky = (float)z->h / z->H;
    if (kx >= 1 && ky >= 1) {  // the mean of everything that falls into a pixel
        if (!src) return;
        float a = z->in, b = z->in + 1;
        while (a < b - 1e-4f && z->out < z->H) {
            float end = (z->out + 1) * ky, take = MIN(b, end) - a;
            for (int x = 0; x < z->W; x++) {
                float x0 = x * kx, x1 = x0 + kx, s[4] = { 0 };
                for (int i = x0; i < z->w && i < x1; i++) {
                    float f = MIN(i + 1.f, x1) - MAX((float)i, x0);
                    u32 p = src[i];
                    s[0] += (p & 255) * f, s[1] += (p >> 8 & 255) * f, s[2] += (p >> 16 & 255) * f,
                        s[3] += (p >> 24) * f;
                }
                for (int c = 0; c < 4; c++) z->acc[x * 4 + c] += s[c] * take;
            }
            a += take;
            if (a >= end - 1e-3f || (z->in == z->h - 1 && a >= b - 1e-4f)) {
                float f = 1 / (kx * ky);
                for (int x = 0; x < z->W; x++) {
                    u32 v = 0;
                    for (int c = 0; c < 4; c++) v |= (u32)clampf(z->acc[x * 4 + c] * f + .5f, 0, 255) << (c * 8);
                    z->row[x] = v;
                }
                po_rows(z->o, z->row, 1, z->W);
                z->out++;
                memset(z->acc, 0, (size_t)z->W * 16);
            }
        }
        z->in++;
        return;
    }
    // larger (or one way each): curves through four neighbours
    u32 *t = z->ring[0];
    memmove(z->ring, z->ring + 1, 3 * sizeof(*z->ring));
    z->ring[3] = t;
    if (src)
        for (int x = 0; x < z->W; x++) {
            float u = (x + .5f) * kx - .5f, w[4];
            int i = floorf(u);
            u32 p[4];
            weights(u - i, w);
            for (int c = 0; c < 4; c++) p[c] = src[CLAMP(i - 1 + c, 0, z->w - 1)];
            t[x] = cubic(p, w);
        }
    else memcpy(t, z->ring[2], (size_t)z->W * 4);
    if (!z->in++)
        for (int i = 0; i < 3; i++) memcpy(z->ring[i], t, (size_t)z->W * 4);
    // the ring now has rows in - 4 to in - 1
    while (z->out < z->H) {
        float v = (z->out + .5f) * ky - .5f, w[4];
        int i = floorf(v);
        if (i + 2 > z->in - 1 && src) break;
        if (i + 2 > z->in - 1 && z->in < z->h + 3) break;
        weights(v - i, w);
        for (int x = 0; x < z->W; x++) {
            u32 p[4];
            for (int c = 0; c < 4; c++) p[c] = z->ring[CLAMP(i - 1 + c - (z->in - 4), 0, 3)][x];
            z->row[x] = cubic(p, w);
        }
        po_rows(z->o, z->row, 1, z->W);
        z->out++;
    }
}

int st_save(const struct sdoc *d, struct ssrc *s, const char *path, int kind, const struct pohow *how, int W, int H,
    volatile float *done, volatile bool *stop, char *err, int en) {
    int w, h, r = -1;
    st_size(s, &d->g, &w, &h);
    if (W < 1) W = w;
    if (H < 1) H = h;
    float z = MIN(1, MAX((float)W / w, (float)H / h));
    z = z > .5f ? 1
                : 1.f / MAX(1, (int)(1 / z / 1.0001f) / 1);  // much smaller: the work is done on a smaller picture too
    if (z < 1 && MAX((float)W / w, (float)H / h) > z) z = MIN(1, z * 2);
    struct maker k;
    if (!maker_open(&k, d, s, z, 2, stop)) return snprintf(err, en, "The picture cannot be read."), -1;
    struct pixout *o = po_open(path, kind, W, H, how, err, en);
    if (!o) return maker_close(&k), -1;
    struct sized q = { .w = k.at.W, .h = k.at.H, .W = W, .H = H, .o = o };
    q.acc = calloc((size_t)W, 16), q.row = malloc((size_t)W * 4);
    for (int i = 0; i < 4; i++) q.ring[i] = calloc(W, 4);
    int m = fx_margin(&d->l, &k.at) + obj_margin(d, k.at.k), rows = CLAMP((int)(1.2e6 / k.at.W) - m, 48, 4096),
        pass = po_passes(o);
    rows = MAX(rows, m / 2);
    bool ok = true;
    for (int e = 0; e < pass && ok; e++) {
        q.in = q.out = 0;
        for (int y = 0; y < k.at.H && ok; y += rows) {
            int y1 = MIN(y + rows, k.at.H);
            struct image *b = part(&k, 0, y, k.at.W, y1);
            if (!b) ok = false;
            for (int i = 0; b && i < b->h; i++) sized_push(&q, b->px + (size_t)i * b->w);
            image_free(b);
            if (done) *done = (e + (float)y1 / k.at.H) / pass;
        }
        for (int i = 0; ok && i < 4; i++) sized_push(&q, NULL);
        if (e + 1 < pass && k.read) {
            rows_close(&k.r), store_free(&k.have);
            ok = rows_open(&k.r, s, k.read);
        }
    }
    if (!po_close(o, ok, err, en)) {
        if (!ok) snprintf(err, en, stop && *stop ? "Stopped" : "There is not enough memory for this picture.");
    } else r = 0;
    free(q.acc), free(q.row);
    for (int i = 0; i < 4; i++) free(q.ring[i]);
    maker_close(&k);
    return r;
}
