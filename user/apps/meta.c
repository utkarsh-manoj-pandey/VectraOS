// SPDX-License-Identifier: GPL-3.0-or-later
// Drawings of Windows programs (WMF and EMF): a list of the calls that made them. They are played on a canvas here, so
// that documents and presentations show their clip art.
#include "convert.h"
#include "ole.h"

#include <math.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

#define SWAP(a, b)            \
    do {                      \
        __typeof__(a) t_ = a; \
        a = b, b = t_;        \
    } while (0)

enum { MO_FREE, MO_PEN, MO_BRUSH, MO_FONT, MO_OTHER };
enum { BR_SOLID, BR_NONE, BR_HATCH, BR_TILE = 3 };

struct mobj {
    u8 kind, style, hatch;
    bool mono;  // the tile is shown in the colours of text
    color col;
    float w;             // of a pen
    struct image *tile;  // of a brush, belongs to the object table
    float high, esc;     // of a font: its height as the file says it, and how far it is turned
    bool bold, italic, under, strike;
    u8 set, face;  // the script, fnt_of()
    int signs;     // sign_font()
    bool plain;    // its glyphs are numbered like those of Arial
};

struct mask {
    int ref;
    u8 a[];
};

struct mdc {  // what SaveDC keeps
    float wox, woy, wex, wey, vox, voy, vex, vey, m[6];
    int mode, align, bk, wind, rop, dir;
    color text, back;
    struct mobj pen, brush, font;
    float x, y;
    struct box clip;
    struct mask *mask;
};

struct mpath {
    char op;
    float v[6];
};

struct play {
    const u8 *b, *r;  // the file and the current record
    size_t n, m;
    bool emf, look;  // look: only how large it is
    int W, H;
    struct image *im, *lay;
    struct canvas c;
    float ox, oy, sx, sy, unit;  // from device units to pixels; unit: pixels for 1/96 inch
    struct mdc d, st[24];
    int ns;
    struct mobj *ob;
    int nob;
    struct mpath *pa;
    int npa, cpa;
    bool in_path, open;
    color pal[256];
    int npal;
    float x0, y0, x1, y1;  // where it draws, when look is set
    double work;
};

// ---- reading ------------------------------------------------------------------------------------
static u32 q32(const struct play *p, size_t at) {
    u32 v = 0;
    if (at + 4 <= p->m) memcpy(&v, p->r + at, 4);
    return v;
}
static u16 q16(const struct play *p, size_t at) {
    u16 v = 0;
    if (at + 2 <= p->m) memcpy(&v, p->r + at, 2);
    return v;
}
static float qi(const struct play *p, size_t at) { return (i32)q32(p, at); }
static float qs(const struct play *p, size_t at) { return (i16)q16(p, at); }
static float qf(const struct play *p, size_t at) {
    u32 v = q32(p, at);
    float f;
    memcpy(&f, &v, 4);
    return isfinite(f) ? f : 0;
}
static color col_of(const struct play *p, u32 v) {
    if (v >> 24 == 1) return (int)(v & 0xFFFF) < p->npal ? p->pal[v & 0xFFFF] : 0xFF000000;
    return 0xFF000000 | (v & 0xFF) << 16 | (v & 0xFF00) | (v >> 16 & 0xFF);
}

// ---- places -------------------------------------------------------------------------------------
static void scales(const struct play *p, float *kx, float *ky) {
    const struct mdc *d = &p->d;
    static const float UNIT[7] = { 1, 1, .1f, .01f, .254f, .0254f, 25.4f / 1440 };  // in millimetres
    if (!p->emf) {  // the picture is as large as the window
        *kx = d->wex ? p->W / d->wex : 1, *ky = d->wey ? p->H / d->wey : 1;
        return;
    }
    if (d->mode >= 2 && d->mode <= 6) {
        float mm = 96 / 25.4f;
        const u8 *h = p->b;
        i32 v[4];
        memcpy(v, h + 72, 16);
        if (v[0] > 0 && v[2] > 0) mm = (float)v[0] / v[2];
        *kx = UNIT[d->mode] * mm, *ky = -*kx;
        return;
    }
    if (d->mode < 7) {
        *kx = *ky = 1;
        return;
    }
    *kx = d->wex && d->vex ? d->vex / d->wex : 1, *ky = d->wey && d->vey ? d->vey / d->wey : 1;
    if (d->mode == 7) {
        float k = MIN(fabsf(*kx), fabsf(*ky));
        *kx = copysignf(k, *kx), *ky = copysignf(k, *ky);
    }
}

static void at(struct play *p, float x, float y, float *X, float *Y) {
    const struct mdc *d = &p->d;
    float kx, ky, a = d->m[0] * x + d->m[2] * y + d->m[4], b = d->m[1] * x + d->m[3] * y + d->m[5];
    if (p->look && !p->emf) {
        *X
        = x, *Y = y;
        p->x0 = MIN(p->x0, x), p->x1 = MAX(p->x1, x), p->y0 = MIN(p->y0, y), p->y1 = MAX(p->y1, y);
        return;
    }
    scales(p, &kx, &ky);
    a = ((a - d->wox) * kx + d->vox - p->ox) * p->sx, b = ((b - d->woy) * ky + d->voy - p->oy) * p->sy;
    *X
    = isfinite(a) ? CLAMP(a, -3e4f, 3e4f) : 0, *Y = isfinite(b) ? CLAMP(b, -3e4f, 3e4f) : 0;
}

static float long_of(struct play *p, float x, float y) {  // how many pixels a step in the units of the file has
    const struct mdc *d = &p->d;
    float kx, ky, a = d->m[0] * x + d->m[2] * y, b = d->m[1] * x + d->m[3] * y;
    scales(p, &kx, &ky);
    float l = hypotf(a * kx * p->sx, b * ky * p->sy);
    return isfinite(l) ? MIN(l, 3e4f) : 0;
}

static bool mirrored(struct play *p) {
    float kx, ky;
    scales(p, &kx, &ky);
    return kx * ky * (p->d.m[0] * p->d.m[3] - p->d.m[1] * p->d.m[2]) < 0;
}

// ---- the path -----------------------------------------------------------------------------------
static void pa_raw(struct play *p, char op, const float *v, int n) {
    if (p->npa == p->cpa) p->pa = realloc(p->pa, (p->cpa = p->cpa * 2 + 64) * sizeof(*p->pa));
    struct mpath *e = &p->pa[p->npa++];
    *e = (struct mpath){ .op = op };
    for (int i = 0; i < n; i++) e->v[i] = v[i];
}
static void pa_move(struct play *p, float x, float y) {
    float v[2];
    at(p, x, y, v, v + 1);
    pa_raw(p, 'M', v, 2);
    p->open = true;
}
static void pa_line(struct play *p, float x, float y) {
    float v[2];
    at(p, x, y, v, v + 1);
    pa_raw(p, 'L', v, 2);
}
static void pa_curve(struct play *p, const float *q) {
    float v[6];
    for (int i = 0; i < 3; i++) at(p, q[i * 2], q[i * 2 + 1], v + i * 2, v + i * 2 + 1);
    pa_raw(p, 'C', v, 6);
}
static void pa_close(struct play *p) {
    pa_raw(p, 'Z', NULL, 0);
    p->open = false;
}
static void pa_start(struct play *p) {  // a line goes on from where the pen is
    if (!p->in_path) p->npa = 0, p->open = false;
    if (!p->open) pa_move(p, p->d.x, p->d.y);
}

static void pa_arc(struct play *p, float cx, float cy, float rx, float ry, float a, float b, bool join) {
    int n = MAX(1, ceilf(fabsf(b - a) / 1.5708f - .01f));
    float s = (b - a) / n, k = 4 / 3.f * tanf(s / 4);
    if (join) pa_line(p, cx + rx * cosf(a), cy + ry * sinf(a));
    else pa_move(p, cx + rx * cosf(a), cy + ry * sinf(a));
    for (int i = 0; i < n; i++, a += s) {
        float c0 = cosf(a), s0 = sinf(a), c1 = cosf(a + s), s1 = sinf(a + s);
        pa_curve(p,
            (float[]){ cx + rx * (c0 - k * s0), cy + ry * (s0 + k * c0), cx + rx * (c1 + k * s1),
                cy + ry * (s1 - k * c1), cx + rx * c1, cy + ry * s1 });
    }
}

static struct box pa_box(const struct play *p, float more) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < p->npa; i++) {
        const struct mpath *e = &p->pa[i];
        int n = e->op == 'C' ? 6 : e->op == 'Z' ? 0 : 2;
        for (int k = 0; k < n; k += 2)
            x0 = MIN(x0, e->v[k]), x1 = MAX(x1, e->v[k]), y0 = MIN(y0, e->v[k + 1]), y1 = MAX(y1, e->v[k + 1]);
    }
    if (x0 > x1) return (struct box){ 0, 0, 0, 0 };
    const struct box c = p->d.clip;
    return (struct box){ MAX(c.x0, floorf(x0 - more)), MAX(c.y0, floorf(y0 - more)), MIN(c.x1, ceilf(x1 + more) + 1),
        MIN(c.y1, ceilf(y1 + more) + 1) };
}

static void pa_onto(const struct play *p, struct canvas *c) {
    p_begin(c);
    for (int i = 0; i < p->npa; i++) {
        const float *v = p->pa[i].v;
        switch (p->pa[i].op) {
        case 'M': p_move(v[0], v[1]); break;
        case 'L': p_line(v[0], v[1]); break;
        case 'C': p_cubic(v[0], v[1], v[2], v[3], v[4], v[5]); break;
        case 'Z': p_close(); break;
        }
    }
}

// ---- painting -----------------------------------------------------------------------------------
// Where a clip path counts or a pattern fills something, that is painted on a layer of its own first.
static struct canvas onto(struct play *p, bool layer) {
    struct canvas c = p->c;
    if (layer) {
        if (!p->lay) p->lay = image_new(p->W, p->H);
        c = image_canvas(p->lay, 1);
    }
    c.clip = p->d.clip;
    return c;
}

static u32 tile_at(const struct play *p, const struct mobj *b, int x, int y) {
    float u = MAX(p->unit, 1);
    if (b->style == BR_TILE && b->tile) {
        int i = (int)(x / u) % b->tile->w, k = (int)(y / u) % b->tile->h;
        u32 v = b->tile->px[k * b->tile->w + i] | 0xFF000000;
        return !b->mono ? v : v == 0xFF000000 ? p->d.text : p->d.back;
    }
    int s = MAX(3, lroundf(8 * u)), t = MAX(1, lroundf(u)), h = b->hatch;
    bool on = ((h == 0 || h == 4) && y % s < t) || ((h == 1 || h == 4) && x % s < t) ||
        ((h == 2 || h == 5) && ((x - y) % s + s) % s < t * 1.4f) || ((h == 3 || h == 5) && (x + y) % s < t * 1.4f);
    return on ? b->col : p->d.bk == 2 ? p->d.back : 0;
}

static void settle(struct play *p, struct box b, const struct mobj *br) {  // puts the layer on the picture
    b = (struct box){ MAX(b.x0, p->d.clip.x0), MAX(b.y0, p->d.clip.y0), MIN(b.x1, p->d.clip.x1),
        MIN(b.y1, p->d.clip.y1) };
    const u8 *mk = p->d.mask ? p->d.mask->a : NULL;
    for (int y = b.y0; y < b.y1; y++) {
        u32 *l = p->lay->px + y * p->W, *o = p->im->px + y * p->W;
        for (int x = b.x0; x < b.x1; x++) {
            u32 v = l[x];
            if (!v) continue;
            l[x] = 0;
            if (br) v = scale8(tile_at(p, br, x, y), v >> 24);
            if (mk) v = scale8(v, mk[y * p->W + x]);
            if (v) o[x] = over(o[x], v);
        }
    }
    p->work += (double)MAX(0, b.x1 - b.x0) * MAX(0, b.y1 - b.y0);
}

static void pa_fill(struct play *p) {
    const struct mobj *b = &p->d.brush;
    if (b->style == BR_NONE || p->d.rop == 11) return;
    bool pat = b->style == BR_HATCH || (b->style == BR_TILE && b->tile), lay = pat || p->d.mask;
    struct box q = pa_box(p, 1);
    if (q.x1 <= q.x0 || q.y1 <= q.y0) return;
    struct canvas c = onto(p, lay);
    pa_onto(p, &c);
    color col = p->d.rop == 1 ? 0xFF000000 : p->d.rop == 16 ? 0xFFFFFFFF : pat ? 0xFFFFFFFF : b->col;
    if (p->d.wind) p_fill(col);
    else p_fill_eo(col);
    if (lay) settle(p, q, pat ? b : NULL);
    p->work += (double)(q.x1 - q.x0) * (q.y1 - q.y0) / 8;
}

static void pa_stroke(struct play *p) {
    const struct mobj *b = &p->d.pen;
    if (b->style == 5 || b->kind != MO_PEN || p->d.rop == 11) return;
    float w = MAX(long_of(p, b->w * .7071f, b->w * .7071f), MAX(p->unit * .75f, .8f));
    struct box q = pa_box(p, w + 1);
    if (q.x1 <= q.x0 || q.y1 <= q.y0) return;
    struct canvas c = onto(p, p->d.mask);
    pa_onto(p, &c);
    static const u8 DASH[5][7] = { { 0 }, { 2, 6, 3 }, { 2, 1, 2 }, { 4, 4, 2, 1, 2 }, { 6, 4, 2, 1, 2, 1, 2 } };
    if (b->style >= 1 && b->style <= 4) {
        float v[6];
        for (int i = 0; i < DASH[b->style][0]; i++) v[i] = DASH[b->style][i + 1] * MAX(w, p->unit);
        p_dashes(v, DASH[b->style][0]);
    }
    p_stroke(w, p->d.rop == 1 ? 0xFF000000 : p->d.rop == 16 ? 0xFFFFFFFF : b->col);
    if (p->d.mask) settle(p, q, NULL);
    p->work += p->npa * 40;
}

static void pa_show(struct play *p, int how) {  // 1 the area, 2 its line
    if (p->in_path) return;
    if (!p->look) {
        if (how & 1) pa_fill(p);
        if (how & 2) pa_stroke(p);
    }
    p->npa = 0, p->open = false;
}

// ---- clipping -----------------------------------------------------------------------------------
static void mask_drop(struct mask **m) {
    if (*m && --(*m)->ref < 1) free(*m);
    *m = NULL;
}

static void clip_all(struct play *p) {
    mask_drop(&p->d.mask);
    p->d.clip = (struct box){ 0, 0, p->W, p->H };
}

static void clip_box(struct play *p, float x0, float y0, float x1, float y1) {  // in pixels
    struct box *c = &p->d.clip;
    if (x0 > x1) SWAP(x0, x1);
    if (y0 > y1) SWAP(y0, y1);
    c->x0 = MAX(c->x0, lroundf(x0)), c->y0 = MAX(c->y0, lroundf(y0)), c->x1 = MIN(c->x1, lroundf(x1)),
    c->y1 = MIN(c->y1, lroundf(y1));
    if (c->x1 < c->x0) c->x1 = c->x0;
    if (c->y1 < c->y0) c->y1 = c->y0;
}

static void clip_path(struct play *p, int mode) {  // the current path
    if (p->look) return;
    if (mode == 5) clip_all(p);
    if (mode != 5 && mode != 1) return;
    float v[5][2];
    int n = 0;
    bool flat = true;
    for (int i = 0; i < p->npa && flat; i++) {
        const struct mpath *e = &p->pa[i];
        if (e->op == 'Z') continue;
        if (e->op == 'C' || n == 5 || (e->op == 'M' && n)) flat = false;
        else v[n][0] = e->v[0], v[n][1] = e->v[1], n++;
    }
#define EQ(a, b) (fabsf(a - b) < .6f)
    if (flat && n >= 4 && (n == 4 || (EQ(v[4][0], v[0][0]) && EQ(v[4][1], v[0][1]))) &&
        ((EQ(v[0][0], v[1][0]) && EQ(v[1][1], v[2][1]) && EQ(v[2][0], v[3][0]) && EQ(v[3][1], v[0][1])) ||
            (EQ(v[0][1], v[1][1]) && EQ(v[1][0], v[2][0]) && EQ(v[2][1], v[3][1]) && EQ(v[3][0], v[0][0]))))
        return clip_box(p, v[0][0], v[0][1], v[2][0], v[2][1]);
#undef EQ
    struct mask *old = p->d.mask, *m = malloc(sizeof(*m) + (size_t)p->W * p->H);
    m->ref = 1;
    struct canvas c = onto(p, true);
    c.clip = (struct box){ 0, 0, p->W, p->H };
    pa_onto(p, &c);
    if (p->d.wind) p_fill(0xFFFFFFFF);
    else p_fill_eo(0xFFFFFFFF);
    size_t all = (size_t)p->W * p->H;
    for (size_t i = 0; i < all; i++) m->a[i] = (p->lay->px[i] >> 24) * (old ? old->a[i] : 255) / 255;
    memset(p->lay->px, 0, all * 4);
    mask_drop(&p->d.mask);
    p->d.mask = m;
    p->work += all;
}

static void region(struct play *p, size_t from) {  // makes a path of it; its numbers are device units
    u32 n = q32(p, from + 8);
    size_t q = from + q32(p, from);
    p->npa = 0;
    for (u32 i = 0; i < n && q + 16 <= p->m && i < 20000; i++, q += 16) {
        float x0 = (qi(p, q) - p->ox) * p->sx, y0 = (qi(p, q + 4) - p->oy) * p->sy, x1 = (qi(p, q + 8) - p->ox) * p->sx,
              y1 = (qi(p, q + 12) - p->oy) * p->sy;
        x0 = CLAMP(x0, -3e4f, 3e4f), x1 = CLAMP(x1, -3e4f, 3e4f), y0 = CLAMP(y0, -3e4f, 3e4f),
        y1 = CLAMP(y1, -3e4f, 3e4f);
        pa_raw(p, 'M', (float[]){ x0, y0 }, 2);
        pa_raw(p, 'L', (float[]){ x1, y0 }, 2);
        pa_raw(p, 'L', (float[]){ x1, y1 }, 2);
        pa_raw(p, 'L', (float[]){ x0, y1 }, 2);
        pa_raw(p, 'Z', NULL, 0);
    }
}

// ---- pictures -----------------------------------------------------------------------------------
static struct image *dib(const u8 *h, size_t nh, const u8 *bits, size_t nb, bool alpha) {
    if (nh < 16) return NULL;
    u32 hs, used = 0, pack = 0;
    memcpy(&hs, h, 4);
    if (hs < 12 || hs > 200 || hs > nh) return NULL;
    u16 deep;
    memcpy(&deep, h + (hs == 12 ? 10 : 14), 2);
    if (hs >= 40) memcpy(&pack, h + 16, 4), memcpy(&used, h + 32, 4);
    u32 pal = (deep <= 8 && deep    ? (used && used <= 256 ? used : 1u << deep)
                      : used <= 256 ? used
                                    : 0) *
            (hs == 12 ? 3 : 4) +
        (pack == 3 && hs == 40 ? 12 : 0);
    if (!bits) bits = h + MIN(nh, (size_t)hs + pal), nb = nh - MIN(nh, (size_t)hs + pal);
    if (pack == 4 || pack == 5) return image_decode_most(bits, nb, 4e6f, NULL, NULL);
    i32 w = 0, hi = 0;
    if (hs == 12) w = g16((struct cut){ h, nh }, 4), hi = g16((struct cut){ h, nh }, 6);
    else memcpy(&w, h + 4, 4), memcpy(&hi, h + 8, 4);
    if (w < 1 || !hi || w > 20000 || hi > 20000 || hi < -20000) return NULL;
    if (alpha && deep == 32 && nb >= (size_t)w * abs(hi) * 4 && (double)w * abs(hi) < 3e7) {
        int H = abs(hi);
        struct image *m = image_new(w, H);
        for (int y = 0; m && y < H; y++)
            memcpy(m->px + (size_t)y * w, bits + (size_t)(hi > 0 ? H - 1 - y : y) * w * 4, w * 4);
        for (size_t i = 0; m && i < (size_t)w * H; i++) {  // no part may be brighter than it is thick
            u32 v = m->px[i], a = v >> 24;
            if ((v & 255) > a || (v >> 8 & 255) > a || (v >> 16 & 255) > a)
                m->px[i] = a << 24 | MIN(v >> 16 & 255, a) << 16 | MIN(v >> 8 & 255, a) << 8 | MIN(v & 255, a);
        }
        return m;
    }
    size_t head = 14 + hs + pal, row = ((size_t)w * MAX(deep, 1) + 31) / 32 * 4,
           all = pack == 1 || pack == 2 ? nb : MIN(nb, row * abs(hi));
    if (all < (pack == 1 || pack == 2 ? 2 : row)) return NULL;
    size_t need = pack == 1 || pack == 2 ? nb : row * abs(hi);
    if (need > 1u << 28) return NULL;
    u8 *o = calloc(1, head + need + 16);
    u32 size = head + need, where = head;
    memcpy(o, "BM", 2), memcpy(o + 2, &size, 4), memcpy(o + 10, &where, 4);
    memcpy(o + 14, h, MIN(nh, (size_t)hs + pal));
    memcpy(o + head, bits, all);
    struct image *m = image_decode_most(o, size, 4e6f, NULL, NULL);
    free(o);
    return m;
}

static u32 rop3(
    int code, u32 s, u32 d, u32 q) {  // one of the 256 ways to combine a picture, what is there and a pattern
    u32 o = 0;
    for (int i = 0; i < 8; i++)
        if (code >> i & 1) o |= (i & 4 ? q : ~q) & (i & 2 ? s : ~s) & (i & 1 ? d : ~d);
    return o | 0xFF000000;
}

// a part of the picture m (NULL: only the brush) goes to a place in the units of the file. gone: a colour that is not
// shown
static void pic_put(struct play *p, struct image *m, float sx, float sy, float sw, float sh, float x, float y, float w,
    float h, u32 rop, float al, i64 gone) {
    float X0, Y0, X1, Y1, X2, Y2;
    at(p, x, y, &X0, &Y0);
    at(p, x + w, y + h, &X1, &Y1);
    at(p, x + w, y, &X2, &Y2);
    if (p->look || p->d.rop == 11) return;
    int code = rop >> 16 & 255;
    if (code == 0xAA || (!m && ((code >> 2 & 0x33) != (code & 0x33)))) return;
    if (m && (sx || sy || sw != m->w || sh != m->h) && sw && sh) {  // only a part of it
        int a = CLAMP(MIN(sx, sx + sw), 0, m->w - 1), b = CLAMP(MIN(sy, sy + sh), 0, m->h - 1),
            c = CLAMP(fabsf(sw), 1, m->w - a), e = CLAMP(fabsf(sh), 1, m->h - b);
        struct image *q = image_new(c, e);
        for (int i = 0; q && i < e; i++) memcpy(q->px + (size_t)i * c, m->px + (size_t)(b + i) * m->w + a, c * 4);
        if (q) m = q;
        else return;
        pic_put(p, m, 0, 0, c, e, x, y, w, h, rop, al, gone);
        image_free(q);
        return;
    }
    if (m && gone >= 0) {
        u32 g = col_of(p, gone);
        for (size_t i = 0; i < (size_t)m->w * m->h; i++)
            if ((m->px[i] | 0xFF000000) == g) m->px[i] = 0;
    }
    bool turned_ = fabsf(X2 - X0) + .5f < fabsf(X1 - X0) || fabsf(Y2 - Y0) > .5f;
    if (m && code == 0xCC) {
        struct canvas c = onto(p, p->d.mask), t;
        struct turn tn;
        struct rect r = { MIN(X0, X1), MIN(Y0, Y1), fabsf(X1 - X0), fabsf(Y1 - Y0) };
        bool mx = X1 < X0, my = Y1 < Y0;
        float deg = 0;
        if (turned_) {
            float lw = hypotf(X2 - X0, Y2 - Y0), lh = hypotf(X1 - X2, Y1 - Y2);
            deg = atan2f(Y2 - Y0, X2 - X0) * 57.29578f;
            r = (struct rect){ (X0 + X1) / 2 - lw / 2, (Y0 + Y1) / 2 - lh / 2, lw, lh };
            mx = my = false;
        }
        if (r.w < 1) r.w = 1;
        if (r.h < 1) r.h = 1;
        struct canvas *o = &c;
        if (deg || mx || my) t = turned(&c, &tn, r, deg, mx, my), o = &t;
        draw_image(o, m, r, 0, al);
        if (p->d.mask) settle(p, (struct box){ 0, 0, p->W, p->H }, NULL);
        p->work += (double)MIN(r.w, p->W) * MIN(r.h, p->H);
        return;
    }
    struct box b = { MAX(p->d.clip.x0, lroundf(MIN(X0, X1))), MAX(p->d.clip.y0, lroundf(MIN(Y0, Y1))),
        MIN(p->d.clip.x1, lroundf(MAX(X0, X1))), MIN(p->d.clip.y1, lroundf(MAX(Y0, Y1))) };
    const u8 *mk = p->d.mask ? p->d.mask->a : NULL;
    const struct mobj *br = &p->d.brush;
    for (int j = b.y0; j < b.y1; j++)
        for (int i = b.x0; i < b.x1; i++) {
            if (mk && mk[j * p->W + i] < 128) continue;
            u32 *o = &p->im->px[j * p->W + i], d = over(0xFFFFFFFF, *o), s = 0,
                q = br->style == BR_NONE ? d
                : br->style == BR_SOLID  ? br->col
                                         : tile_at(p, br, i, j);
            if (m) {
                int a = (i + .5f - X0) / (X1 - X0) * m->w, e = (j + .5f - Y0) / (Y1 - Y0) * m->h;
                s = m->px[(size_t)CLAMP(e, 0, m->h - 1) * m->w + CLAMP(a, 0, m->w - 1)];
            }
            u32 r = rop3(code, s, d, q);
            if (r != d) *o = r;  // white on what is still empty stays empty
        }
    p->work += (double)MAX(0, b.x1 - b.x0) * MAX(0, b.y1 - b.y0) * 4;
}

// ---- words --------------------------------------------------------------------------------------
static void words(struct play *p, float x, float y, const u32 *s, int n, const float *dx, int opt, const float *box_) {
    struct mdc *d = &p->d;
    const struct mobj *f = &d->font;
    if (d->align & 1) x = d->x, y = d->y;
    float X
    , Y, up, down, one = long_of(p, 0, 1), wide = long_of(p, 1, 0);
    at(p, x, y, &X, &Y);
    if (box_ && opt & 2) {  // the ground of a cell
        p->npa = p->in_path ? p->npa : 0;
        struct mobj keep = d->brush;
        d->brush = (struct mobj){ .kind = MO_BRUSH, .col = d->back };
        pa_move(p, box_[0], box_[1]), pa_line(p, box_[2], box_[1]), pa_line(p, box_[2], box_[3]),
            pa_line(p, box_[0], box_[3]), pa_close(p);
        pa_show(p, 1);
        d->brush = keep;
    }
    if (p->look || n < 1 || p->in_path) return;
    fnt_rise(f->face, 1, &up, &down);
    float size = f->high < 0 ? -f->high * one : f->high > 0 ? f->high * one / (up + down) : 16 * p->unit;
    if (size < .5f || size > 4000) return;
    int face = fnt_face(f->face, f->bold | f->italic << 1);
    char (*t)[5] = malloc(n * 5);
    float *w = malloc(n * sizeof(*w)), all = 0;
    for (int i = 0; i < n; i++) {
        u32 c = s[i];
        if (f->signs) c = sign_of(f->signs, c & 255) ?: c;
        if (c < 32) c = ' ';
        t[i][utf8_put(t[i], c)] = 0;
        w[i] = dx ? dx[i] * wide : text_w(face, size, t[i]);
        all += w[i];
    }
    float turn_ = atan2f(d->m[1], d->m[0]) * 57.29578f - f->esc,
          base = (d->align & 24) == 24 ? 0
        : (d->align & 24) == 8         ? -down * size
                                       : up * size;
    float from = (d->align & 6) == 6 ? -all / 2 : (d->align & 6) == 2 ? -all : 0;
    struct box old = d->clip;
    if (box_ && opt & 4) {
        float a, b, c, e;
        at(p, box_[0], box_[1], &a, &b), at(p, box_[2], box_[3], &c, &e);
        clip_box(p, a, b, c, e);
    }
    struct canvas c = onto(p, d->mask), q, *o = &c;
    struct turn tn;
    if (fabsf(turn_) > .05f)
        q = turned(
            &c, &tn,
            (struct rect) {
                X
                , Y, 0, 0
            },
            turn_, false, false),
        o = &q;
    if (d->bk == 2 && !(opt & 2))
        fill(
            o,
            (struct rect) {
                X
                +from, Y + base - up *size, all, (up + down) * size
            },
            d->back);
    float px = X
    +from, top = Y + base - font_asc(face, size);
    if (dx) {
        for (int i = 0; i < n; px += w[i++])
            if (t[i][0] != ' ') text(o, face, size, px, top, t[i], d->text);
    } else {
        char *line_ = malloc(n * 4 + 1);
        int k = 0;
        for (int i = 0; i < n; i++) k += sprintf(line_ + k, "%s", t[i]);
        text(o, face, size, px, top, line_, d->text);
        free(line_);
    }
    if (f->under)
        fill(
            o,
            (struct rect) {
                X
                +from, Y + base + size * .1f, all, MAX(1, size * .06f)
            },
            d->text);
    if (f->strike)
        fill(
            o,
            (struct rect) {
                X
                +from, Y + base - size * .3f, all, MAX(1, size * .06f)
            },
            d->text);
    if (d->mask) {
        float r = fabsf(from) + all + size * 2;
        bool flat = fabsf(turn_) <= .05f;
        settle(p, flat ? (struct box){ X + from - size, Y + base - size * 2, X + from + all + size * 2, Y + base + size * 2 } : (struct box){ X - r, Y - r, X + r, Y + r }, NULL);
    }
    d->clip = old;
    if (d->align & 1 && wide > 0) d->x += all / wide;
    p->work += n * size * size;
    free(t), free(w);
}

// ---- things that are kept -----------------------------------------------------------------------
static void obj_drop(struct mobj *o) {
    if (o->tile) image_free(o->tile);
    *o = (struct mobj){ 0 };
}

static struct mobj *obj_at(struct play *p, u32 i) {
    if (i >= 4096) return NULL;
    if ((int)i >= p->nob) {
        p->ob = realloc(p->ob, (i + 1) * sizeof(*p->ob));
        memset(p->ob + p->nob, 0, (i + 1 - p->nob) * sizeof(*p->ob));
        p->nob = i + 1;
    }
    return &p->ob[i];
}

static void obj_put(struct play *p, i64 at_, struct mobj o) {  // at_ -1: the first free place
    if (at_ < 0)
        for (at_ = 0; at_ < p->nob && p->ob[at_].kind; at_++) {}
    struct mobj *k = obj_at(p, at_);
    if (!k) {
        obj_drop(&o);
        return;
    }
    if (k->tile && p->d.brush.tile == k->tile) p->d.brush.tile = NULL;
    for (int i = 0; i < p->ns; i++)
        if (k->tile && p->st[i].brush.tile == k->tile) p->st[i].brush.tile = NULL;
    obj_drop(k);
    *k = o;
}

static void obj_take(struct play *p, const struct mobj *o) {
    if (o->kind == MO_PEN) p->d.pen = *o;
    else if (o->kind == MO_BRUSH) p->d.brush = *o;
    else if (o->kind == MO_FONT) p->d.font = *o;
}

static struct mobj font_make(
    float high, float esc, int weight, bool italic, bool under, bool strike, int set, const char *name) {
    struct mobj o = { .kind = MO_FONT,
        .high = high,
        .esc = esc / 10,
        .bold = weight >= 600,
        .italic = italic,
        .under = under,
        .strike = strike,
        .set = set };
    o.face = fnt_of(name);
    o.signs = sign_font(name);
    o.plain = strcasestr(name, "arial") || strcasestr(name, "times") || strcasestr(name, "courier");
    return o;
}

static void stock(struct play *p, u32 k) {
    static const color B[5] = { 0xFFFFFFFF, 0xFFC0C0C0, 0xFF808080, 0xFF404040, 0xFF000000 };
    if (k < 5) p->d.brush = (struct mobj){ .kind = MO_BRUSH, .col = B[k] };
    else if (k == 5) p->d.brush = (struct mobj){ .kind = MO_BRUSH, .style = BR_NONE };
    else if (k == 6 || k == 7 || k == 19)
        p->d.pen = (struct mobj){ .kind = MO_PEN, .col = k == 6 ? 0xFFFFFFFF : 0xFF000000 };
    else if (k == 8) p->d.pen = (struct mobj){ .kind = MO_PEN, .style = 5 };
    else if (k >= 10 && k <= 17 && k != 15)
        p->d.font =
            font_make(0, 0, k == 13 ? 700 : 400, false, false, false, 0, k <= 11 || k == 16 ? "Courier New" : "Arial");
    else if (k == 18) p->d.brush = (struct mobj){ .kind = MO_BRUSH, .col = 0xFFFFFFFF };
}

static void dc_save(struct play *p) {
    if (p->ns == LEN(p->st)) return;
    p->st[p->ns++] = p->d;
    if (p->d.mask) p->d.mask->ref++;
}

static void dc_back(struct play *p, int k) {
    int to = k < 0 ? p->ns + k : k - 1;
    if (to < 0 || to >= p->ns) return;
    while (p->ns > to) {
        mask_drop(&p->d.mask);
        p->d = p->st[--p->ns];
    }
}

// ---- shapes -------------------------------------------------------------------------------------
static void box_put(struct play *p, float l, float t, float r, float b, float rx, float ry) {
    if (!p->in_path) p->npa = 0;
    rx = MIN(fabsf(rx), fabsf(r - l)) / 2, ry = MIN(fabsf(ry), fabsf(b - t)) / 2;
    if (l > r) SWAP(l, r);
    if (t > b) SWAP(t, b);
    if (rx > 0 && ry > 0) {
        const float q = 1.5707963f;
        pa_arc(p, l + rx, t + ry, rx, ry, -2 * q, -q, false);
        pa_arc(p, r - rx, t + ry, rx, ry, -q, 0, true);
        pa_arc(p, r - rx, b - ry, rx, ry, 0, q, true);
        pa_arc(p, l + rx, b - ry, rx, ry, q, 2 * q, true);
    } else pa_move(p, l, t), pa_line(p, r, t), pa_line(p, r, b), pa_line(p, l, b);
    pa_close(p);
    pa_show(p, 3);
}

static void arc_put(struct play *p, const float *v,
    int kind) {  // 0 an open arc, 1 chord, 2 pie, 3 on from the pen, 4 the whole ellipse
    float cx = (v[0] + v[2]) / 2, cy = (v[1] + v[3]) / 2, rx = fabsf(v[2] - v[0]) / 2, ry = fabsf(v[3] - v[1]) / 2,
          a = 0, b = 6.2831853f;
    if (kind == 3) pa_start(p);
    else if (!p->in_path) p->npa = 0;
    if (rx <= 0 || ry <= 0) return;
    if (kind != 4) {
        a = atan2f((v[5] - cy) / ry, (v[4] - cx) / rx), b = atan2f((v[7] - cy) / ry, (v[6] - cx) / rx);
        bool up = (p->d.dir == 2) != mirrored(p);
        if (up && b <= a) b += 6.2831853f;
        if (!up && b >= a) b -= 6.2831853f;
    }
    pa_arc(p, cx, cy, rx, ry, a, b, kind == 3);
    if (kind == 2) pa_line(p, cx, cy);
    if (kind == 1 || kind == 2 || kind == 4) pa_close(p);
    if (kind == 3) p->d.x = cx + rx * cosf(b), p->d.y = cy + ry * sinf(b);
    pa_show(p, kind == 0 || kind == 3 ? 2 : 3);
}

static float *points(const struct play *p, size_t from, u32 n, bool small) {
    size_t one = small ? 4 : 8;
    if (!n || n > 1u << 20 || from > p->m || (p->m - from) / one < n) return NULL;
    float *v = malloc(n * 2 * sizeof(*v));
    for (u32 i = 0; i < n * 2; i++) v[i] = small ? qs(p, from + i * 2) : qi(p, from + i * 4);
    return v;
}

static void poly(struct play *p, const float *v, u32 n, bool close) {
    pa_move(p, v[0], v[1]);
    for (u32 i = 1; i < n; i++) pa_line(p, v[i * 2], v[i * 2 + 1]);
    if (close) pa_close(p);
}

// ---- WMF ----------------------------------------------------------------------------------------
static void wmf_text(struct play *p, float x, float y, size_t from, int n, size_t dx, int opt, const float *box_) {
    n = MIN(n, from < p->m ? (int)MIN(p->m - from, 60000) : 0);
    if (n < 1) return words(p, x, y, NULL, 0, NULL, opt, box_);
    u32 *s = malloc(n * sizeof(*s));
    float *w = NULL;
    int cp = p->d.font.signs ? 0 : cp_of_font(p->d.font.set), k = 0, set = p->d.font.set;
    bool twin = set == 128 || set == 129 || set == 130 || set == 134 ||
        set == 136;  // letters of two bytes, which no font of ours has
    if (dx && dx + n * 2 <= p->m) w = malloc(n * sizeof(*w));
    for (int i = 0; i < n; i++, k++) {
        u8 c = p->r[from + i];
        if (w) w[k] = qs(p, dx + i * 2);
        if (twin && c > 0x80 && !(set == 128 && c >= 0xA0 && c < 0xE0) && i + 1 < n) {
            s[k] = 0x25A1, i++;
            if (w) w[k] += qs(p, dx + i * 2);
        } else s[k] = twin && c > 0x80 ? 0x25A1 : cp && cp != 42 ? cp_char(cp, c) ?: ' ' : c;
    }
    words(p, x, y, s, k, w, opt, box_);
    free(s), free(w);
}

static void wmf_one(struct play *p, int fn) {
#define W_(i) qs(p, (i) * 2)
    struct mdc *d = &p->d;
    float *v;
    switch (fn) {
    case 0x020B: d->wox = W_(1), d->woy = W_(0); break;
    case 0x020C:
        if (W_(1) && W_(0)) d->wex = W_(1), d->wey = W_(0);
        break;
    case 0x020F: d->wox += W_(1), d->woy += W_(0); break;
    case 0x0410:
        if (W_(0) && W_(2)) d->wey *= W_(1) / W_(0), d->wex *= W_(3) / W_(2);
        if (!d->wex || !d->wey) d->wex = d->wey = 1;
        break;
    case 0x0102: d->bk = W_(0); break;
    case 0x0104: d->rop = W_(0); break;
    case 0x0106: d->wind = W_(0) == 2; break;
    case 0x012E: d->align = W_(0); break;
    case 0x0201: d->back = col_of(p, q32(p, 0)); break;
    case 0x0209: d->text = col_of(p, q32(p, 0)); break;
    case 0x001E: dc_save(p); break;
    case 0x0127: dc_back(p, W_(0)); break;
    case 0x02FA:
        obj_put(p, -1,
            (struct mobj){ .kind = MO_PEN, .style = q16(p, 0) & 15, .w = fabsf(W_(1)), .col = col_of(p, q32(p, 6)) });
        break;
    case 0x02FC: {
        int s = q16(p, 0);
        obj_put(p, -1,
            (struct mobj){ .kind = MO_BRUSH,
                .style = s == 1 ? BR_NONE
                    : s == 2    ? BR_HATCH
                                : BR_SOLID,
                .hatch = q16(p, 6) & 7,
                .col = col_of(p, q32(p, 2)) });
        break;
    }
    case 0x02FB: {
        char name[33] = "";
        if (p->m > 18) memcpy(name, p->r + 18, MIN(p->m - 18, 32));
        obj_put(p, -1,
            font_make(W_(0), W_(2), W_(4), q16(p, 10) & 255, q16(p, 10) >> 8, q16(p, 12) & 255, q16(p, 12) >> 8, name));
        break;
    }
    case 0x0142:
        obj_put(p, -1,
            (struct mobj){ .kind = MO_BRUSH,
                .style = BR_TILE,
                .mono = q16(p, 0) == 3 && q16(p, 18) == 1,
                .col = 0xFF808080,
                .tile = p->look || p->m < 8 ? NULL : dib(p->r + 4, p->m - 4, NULL, 0, false) });
        break;
    case 0x01F9: obj_put(p, -1, (struct mobj){ .kind = MO_BRUSH, .style = BR_SOLID, .col = 0xFF808080 }); break;
    case 0x00F7:
        p->npal = MIN(q16(p, 2), 256);
        for (int i = 0; i < p->npal; i++) p->pal[i] = col_of(p, q32(p, 4 + i * 4) & 0xFFFFFF);
        obj_put(p, -1, (struct mobj){ .kind = MO_OTHER });
        break;
    case 0x06FF:
    case 0x00F8:
    case 0x02FD:
    case 0x06FE: obj_put(p, -1, (struct mobj){ .kind = MO_OTHER }); break;
    case 0x012D:
        if (q16(p, 0) < p->nob) obj_take(p, &p->ob[q16(p, 0)]);
        break;
    case 0x01F0:
        if (q16(p, 0) < p->nob) {  // what is in use stays until another one is taken
            struct mobj *o = &p->ob[q16(p, 0)];
            if (o->tile && d->brush.tile == o->tile) d->brush.tile = NULL, d->brush.style = BR_SOLID;
            for (int i = 0; i < p->ns; i++)
                if (o->tile && p->st[i].brush.tile == o->tile) p->st[i].brush.tile = NULL;
            obj_drop(o);
        }
        break;
    case 0x0214: d->x = W_(1), d->y = W_(0); break;
    case 0x0213:
        pa_start(p);
        pa_line(p, d->x = W_(1), d->y = W_(0));
        pa_show(p, 2);
        break;
    case 0x0324:
    case 0x0325: {
        int n = q16(p, 0);
        n = MIN(n, (int)(p->m / 4));
        if (!(v = points(p, 2, n, true)) && !(v = points(p, 2, n -= 1, true))) break;
        p->npa = 0;
        poly(p, v, n, fn == 0x0324);
        pa_show(p, fn == 0x0324 ? 3 : 2);
        free(v);
        break;
    }
    case 0x0538: {
        int k = q16(p, 0);
        size_t q = 2 + k * 2;
        p->npa = 0;
        for (int i = 0; i < k && q < p->m; i++) {
            int n = q16(p, 2 + i * 2);
            if (!(v = points(p, q, n, true))) break;
            poly(p, v, n, true);
            free(v);
            q += n * 4;
        }
        pa_show(p, 3);
        break;
    }
    case 0x041B: box_put(p, W_(3), W_(2), W_(1), W_(0), 0, 0); break;
    case 0x061C: box_put(p, W_(5), W_(4), W_(3), W_(2), W_(1), W_(0)); break;
    case 0x0418: arc_put(p, (float[]){ W_(3), W_(2), W_(1), W_(0), 0, 0, 0, 0 }, 4); break;
    case 0x0817:
    case 0x081A:
    case 0x0830:
        arc_put(p, (float[]){ W_(7), W_(6), W_(5), W_(4), W_(3), W_(2), W_(1), W_(0) },
            fn == 0x0817       ? 0
                : fn == 0x0830 ? 1
                               : 2);
        break;
    case 0x0521: {
        int n = q16(p, 0);
        size_t e = 2 + (n + 1) / 2 * 2;
        wmf_text(p, qs(p, e + 2), qs(p, e), 2, n, 0, 0, NULL);
        break;
    }
    case 0x0A32: {
        int n = q16(p, 4), opt = q16(p, 6);
        bool cell = opt & 6;
        size_t s = cell ? 16 : 8;
        wmf_text(
            p, W_(1), W_(0), s, n, s + (n + 1) / 2 * 2, opt, cell ? (float[]){ W_(4), W_(5), W_(6), W_(7) } : NULL);
        break;
    }
    case 0x0416:
        if (!p->look) {
            float a, b, c, e;
            at(p, W_(3), W_(2), &a, &b), at(p, W_(1), W_(0), &c, &e);
            clip_box(p, a, b, c, e);
        }
        break;
    case 0x061D: pic_put(p, NULL, 0, 0, 0, 0, W_(5), W_(4), W_(3), W_(2), q32(p, 0), 1, -1); break;
    case 0x0940:
    case 0x0B41:
    case 0x0F43: {
        bool own = fn == 0x0F43, stretch = fn != 0x0940;
        int k = own ? 3 : 2;                     // the first number after the way to combine
        size_t h = (k + (stretch ? 8 : 6)) * 2;  // where the picture begins
        if (p->m <= h + 12) {                    // no picture: a pattern
            if (stretch) pic_put(p, NULL, 0, 0, 0, 0, W_(k + 8), W_(k + 7), W_(k + 6), W_(k + 5), q32(p, 0), 1, -1);
            else pic_put(p, NULL, 0, 0, 0, 0, W_(k + 6), W_(k + 5), W_(k + 4), W_(k + 3), q32(p, 0), 1, -1);
            break;
        }
        struct image *m = p->look ? NULL : dib(p->r + h, p->m - h, NULL, 0, false);
        if (!m && !p->look) break;
        if (stretch)
            pic_put(p, m, W_(k + 3), W_(k + 2), W_(k + 1), W_(k), W_(k + 7), W_(k + 6), W_(k + 5), W_(k + 4), q32(p, 0),
                1, -1);
        else
            pic_put(p, m, W_(k + 1), W_(k), W_(k + 3), W_(k + 2), W_(k + 5), W_(k + 4), W_(k + 3), W_(k + 2), q32(p, 0),
                1, -1);
        image_free(m);
        break;
    }
    }
#undef W_
}

static void wmf_play(struct play *p, size_t from) {
    for (size_t a = from; a + 6 <= p->n && p->work < 6e8;) {
        u32 size;
        u16 fn;
        memcpy(&size, p->b + a, 4), memcpy(&fn, p->b + a + 4, 2);
        if (size < 3 || !fn) return;
        size_t len = (size_t)size * 2;
        p->r = p->b + a + 6, p->m = MIN(len, p->n - a) - 6;
        wmf_one(p, fn);
        if (len > p->n - a) return;
        a += len;
    }
}

// ---- EMF ----------------------------------------------------------------------------------------
static struct image *emf_pic(struct play *p, size_t bmi, bool alpha) {  // from the four numbers that say where it is
    size_t h = q32(p, bmi), nh = q32(p, bmi + 4), b = q32(p, bmi + 8), nb = q32(p, bmi + 12);
    if (p->look || !nh || h >= p->m || nh > p->m - h || b >= p->m || !nb) return NULL;
    return dib(p->r + h, nh, p->r + b, MIN(nb, p->m - b), alpha);
}

static void emf_text(struct play *p, bool wide) {
    size_t s = q32(p, 48), dx = q32(p, 72);
    u32 n = q32(p, 44), opt = q32(p, 52);
    float box_[4] = { qi(p, 56), qi(p, 60), qi(p, 64), qi(p, 68) }, *w = NULL;
    bool cell = opt & 6 && box_[2] > box_[0];
    if (s > p->m || n > (p->m - s) / (wide ? 2 : 1)) n = 0;
    u32 *t = malloc((n + 1) * sizeof(*t));
    int cp = p->d.font.signs ? 0 : cp_of_font(p->d.font.set), k = 0;
    if (dx && n && dx < p->m && (p->m - dx) / (opt & 0x2000 ? 8 : 4) >= n) w = malloc(n * sizeof(*w));
    for (u32 i = 0; i < n; i++) {
        u32 c = wide ? q16(p, s + i * 2) : cp && cp != 42 ? cp_char(cp, p->r[s + i]) ?: ' ' : p->r[s + i];
        float step = w ? qi(p, dx + i * (opt & 0x2000 ? 8 : 4)) : 0;
        if (opt & 16) c = p->d.font.plain && c < 98 ? c + 29 : ' ';  // numbers of glyphs
        if (wide && c >= 0xDC00 && c < 0xE000 && k && t[k - 1] >= 0xD800 && t[k - 1] < 0xDC00) {
            t[k - 1] = 0x10000 + ((t[k - 1] - 0xD800) << 10) + (c - 0xDC00);
            if (w) w[k - 1] += step;
            continue;
        }
        if (w) w[k] = step;
        t[k++] = c;
    }
    words(p, qi(p, 36), qi(p, 40), t, k, w, opt, cell ? box_ : NULL);
    free(t), free(w);
}

static void emf_one(struct play *p, u32 fn) {
#define I(i) qi(p, i)
    struct mdc *d = &p->d;
    float *v;
    switch (fn) {
    case 2:
    case 3:
    case 4:
    case 5:
    case 6:
    case 85:
    case 86:
    case 87:
    case 88:
    case 89: {
        bool small = fn >= 85;
        int k = small ? fn - 83 : fn;  // 2 curves, 3 area, 4 line, 5 curves on, 6 line on
        u32 n = q32(p, 24);
        if (!(v = points(p, 28, n, small))) break;
        if (k == 5 || k == 6) pa_start(p);
        else if (!p->in_path) p->npa = 0;
        if (k == 3 || k == 4) poly(p, v, n, k == 3);
        else {
            u32 i = 0;
            if (k == 2) pa_move(p, v[0], v[1]), i = 1;
            if (k == 6)
                for (; i < n; i++) pa_line(p, v[i * 2], v[i * 2 + 1]);
            else
                for (; i + 3 <= n; i += 3) pa_curve(p, v + i * 2);
            if (k != 2) d->x = v[n * 2 - 2], d->y = v[n * 2 - 1];
        }
        if (k == 4 || k == 2) p->open = false;
        pa_show(p, k == 3 ? 3 : 2);
        free(v);
        break;
    }
    case 7:
    case 8:
    case 90:
    case 91: {
        bool small = fn >= 90, close = fn == 8 || fn == 91;
        u32 k = q32(p, 24);
        size_t q = 32 + (size_t)k * 4;
        if (!p->in_path) p->npa = 0;
        for (u32 i = 0; i < k && q < p->m; i++) {
            u32 n = q32(p, 32 + i * 4);
            if (!(v = points(p, q, n, small))) break;
            poly(p, v, n, close);
            p->open = false;
            free(v);
            q += (size_t)n * (small ? 4 : 8);
        }
        pa_show(p, close ? 3 : 2);
        break;
    }
    case 9:
        if (I(8) && I(12)) d->wex = I(8), d->wey = I(12);
        break;
    case 10: d->wox = I(8), d->woy = I(12); break;
    case 11:
        if (I(8) && I(12)) d->vex = I(8), d->vey = I(12);
        break;
    case 12: d->vox = I(8), d->voy = I(12); break;
    case 15: break;
    case 17: d->mode = I(8); break;
    case 18: d->bk = I(8); break;
    case 19: d->wind = I(8) == 2; break;
    case 20: d->rop = I(8); break;
    case 22: d->align = I(8); break;
    case 24: d->text = col_of(p, q32(p, 8)); break;
    case 25: d->back = col_of(p, q32(p, 8)); break;
    case 27:
        d->x = I(8), d->y = I(12);
        if (p->in_path) pa_move(p, d->x, d->y);
        break;
    case 30:
        if (!p->look) {
            float a, b, c, e;
            at(p, I(8), I(12), &a, &b), at(p, I(16), I(20), &c, &e);
            clip_box(p, a, b, c, e);
        }
        break;
    case 31:
        if (I(12) && I(20)) d->vex *= I(8) / I(12), d->vey *= I(16) / I(20);
        break;
    case 32:
        if (I(12) && I(20)) d->wex *= I(8) / I(12), d->wey *= I(16) / I(20);
        break;
    case 33: dc_save(p); break;
    case 34: dc_back(p, I(8)); break;
    case 35:
        for (int i = 0; i < 6; i++) d->m[i] = qf(p, 8 + i * 4);
        break;
    case 36: {
        float a[6], b[6];
        int how = I(32);
        for (int i = 0; i < 6; i++) a[i] = qf(p, 8 + i * 4), b[i] = d->m[i];
        if (how == 1) memcpy(d->m, (float[]){ 1, 0, 0, 1, 0, 0 }, sizeof(d->m));
        else if (how == 4) memcpy(d->m, a, sizeof(a));
        else if (how == 2 || how == 3) {
            const float *x = how == 2 ? a : b, *y = how == 2 ? b : a;  // x first, then y
            float o[6] = { x[0] * y[0] + x[1] * y[2], x[0] * y[1] + x[1] * y[3], x[2] * y[0] + x[3] * y[2],
                x[2] * y[1] + x[3] * y[3], x[4] * y[0] + x[5] * y[2] + y[4], x[4] * y[1] + x[5] * y[3] + y[5] };
            memcpy(d->m, o, sizeof(o));
        }
        break;
    }
    case 37: {
        u32 k = q32(p, 8);
        if (k >> 31) stock(p, k & 0x7FFFFFFF);
        else if ((int)k < p->nob && k < 4096) obj_take(p, &p->ob[k]);
        break;
    }
    case 38:
        obj_put(p, q32(p, 8),
            (struct mobj){ .kind = MO_PEN, .style = q32(p, 12) & 15, .w = fabsf(I(16)), .col = col_of(p, q32(p, 24)) });
        break;
    case 95: {
        u32 st = q32(p, 28);
        obj_put(p, q32(p, 8),
            (struct mobj){ .kind = MO_PEN,
                .style = (st & 15) == 7 ? 1
                    : (st & 15) == 8    ? 2
                    : q32(p, 36) == 1   ? 5
                                        : st & 15,
                .w = st & 0x10000 ? q32(p, 32) : 0,
                .col = col_of(p, q32(p, 40)) });
        break;
    }
    case 39: {
        u32 s = q32(p, 12);
        obj_put(p, q32(p, 8),
            (struct mobj){ .kind = MO_BRUSH,
                .style = s == 1 ? BR_NONE
                    : s == 2    ? BR_HATCH
                                : BR_SOLID,
                .hatch = q32(p, 20) & 7,
                .col = col_of(p, q32(p, 16)) });
        break;
    }
    case 93:
    case 94:
        obj_put(p, q32(p, 8),
            (struct mobj){ .kind = MO_BRUSH,
                .style = BR_TILE,
                .mono = fn == 93,
                .col = 0xFF808080,
                .tile = emf_pic(p, 16, false) });
        break;
    case 40: {
        u32 k = q32(p, 8);
        if (k < 4096 && (int)k < p->nob) {
            struct mobj *o = &p->ob[k];
            if (o->tile && d->brush.tile == o->tile) d->brush.tile = NULL, d->brush.style = BR_SOLID;
            for (int i = 0; i < p->ns; i++)
                if (o->tile && p->st[i].brush.tile == o->tile) p->st[i].brush.tile = NULL;
            obj_drop(o);
        }
        break;
    }
    case 82: {
        char name[100];
        int k = 0;
        for (int i = 0; i < 32; i++) {
            u16 c = q16(p, 40 + i * 2);
            if (!c) break;
            k += utf8_put(name + k, c);
        }
        name[k] = 0;
        u32 f = q32(p, 32);
        obj_put(p, q32(p, 8), font_make(I(12), I(20), I(28), f & 255, f >> 8 & 255, f >> 16 & 255, f >> 24, name));
        break;
    }
    case 41: {
        float a = -qf(p, 20) / 57.29578f, s = -qf(p, 24) / 57.29578f, r = q32(p, 16);
        s = CLAMP(s, -6.2831853f, 6.2831853f);
        pa_start(p);
        pa_arc(p, I(8), I(12), r, r, a, a + s, true);
        d->x = I(8) + r * cosf(a + s), d->y = I(12) + r * sinf(a + s);
        pa_show(p, 2);
        break;
    }
    case 42: arc_put(p, (float[]){ I(8), I(12), I(16), I(20), 0, 0, 0, 0 }, 4); break;
    case 43: box_put(p, I(8), I(12), I(16), I(20), 0, 0); break;
    case 44: box_put(p, I(8), I(12), I(16), I(20), I(24), I(28)); break;
    case 45:
    case 46:
    case 47:
    case 55:
        arc_put(p, (float[]){ I(8), I(12), I(16), I(20), I(24), I(28), I(32), I(36) }, fn == 55 ? 3 : fn - 45);
        break;
    case 54:
        pa_start(p);
        pa_line(p, d->x = I(8), d->y = I(12));
        pa_show(p, 2);
        break;
    case 56:
    case 92: {
        bool small = fn == 92;
        u32 n = q32(p, 24);
        size_t t = 28 + (size_t)n * (small ? 4 : 8);
        if (!(v = points(p, 28, n, small)) || t + n > p->m) {
            free(v);
            break;
        }
        pa_start(p);
        for (u32 i = 0; i < n; i++) {
            int k = p->r[t + i] & 6;
            if (k == 6) pa_move(p, v[i * 2], v[i * 2 + 1]);
            else if (k == 2) pa_line(p, v[i * 2], v[i * 2 + 1]);
            else if (k == 4 && i + 3 <= n) pa_curve(p, v + i * 2), i += 2;
            if (p->r[t + i] & 1) pa_close(p);
            d->x = v[i * 2], d->y = v[i * 2 + 1];
        }
        pa_show(p, 2);
        free(v);
        break;
    }
    case 57: d->dir = I(8); break;
    case 59: p->in_path = true, p->npa = 0, p->open = false; break;
    case 60: p->in_path = false; break;
    case 61:
        if (p->npa) pa_close(p);
        break;
    case 62: p->in_path = false, pa_show(p, 1); break;
    case 63: p->in_path = false, pa_show(p, 3); break;
    case 64: p->in_path = false, pa_show(p, 2); break;
    case 67: p->in_path = false, clip_path(p, I(8)), p->npa = 0; break;
    case 68: p->in_path = false, p->npa = 0; break;
    case 75:
        if (p->look) break;
        if (!q32(p, 8)) clip_all(p);
        else {
            int keep = d->wind;
            region(p, 16), d->wind = 1, clip_path(p, I(12)), d->wind = keep, p->npa = 0;
        }
        break;
    case 71:
    case 74: {
        struct mobj old = d->brush;
        if (fn == 71 && q32(p, 28) < (u32)p->nob) obj_take(p, &p->ob[q32(p, 28)]);
        region(p, fn == 71 ? 32 : 28);
        pa_show(p, 1);
        d->brush = old;
        break;
    }
    case 76:
    case 77:
    case 78:
    case 114:
    case 116: {
        struct image *m = emf_pic(p, 84, fn == 114 && q32(p, 40) >> 24 == 1);
        if (!m && (q32(p, 88) || p->look) && !p->look) break;
        float w = fn == 76 || fn == 78 ? I(32) : I(100), h = fn == 76 || fn == 78 ? I(36) : I(104);
        if (m && (fn == 76 || fn == 78)) w = MIN(w, m->w), h = MIN(h, m->h);
        pic_put(p, m, I(44), I(48), w, h, I(24), I(28), I(32), I(36), fn == 114 || fn == 116 ? 0xCC0020 : q32(p, 40),
            fn == 114 ? (q32(p, 40) >> 16 & 255) / 255.f : 1, fn == 116 ? q32(p, 40) & 0xFFFFFF : -1);
        image_free(m);
        break;
    }
    case 80:
    case 81: {
        struct image *m = emf_pic(p, 48, false);
        if (!m && !p->look) break;
        float dw = I(72), dh = I(76), sy = I(36);
        if (fn == 80) {
            float kx, ky;
            scales(p, &kx, &ky);
            dw = I(40) / fabsf(kx), dh = I(44) / fabsf(ky);
        }
        if (m) sy = m->h - sy - I(44);  // counted from below
        pic_put(p, m, I(32), sy, I(40), I(44), I(24), I(28), dw, dh, fn == 80 ? 0xCC0020 : q32(p, 68), 1, -1);
        image_free(m);
        break;
    }
    case 83: emf_text(p, false); break;
    case 84: emf_text(p, true); break;
    case 108: {
        u32 n = q32(p, 16), opt = q32(p, 20);
        size_t s = opt & 0x100 ? 36 : 52, one = opt & 0x200 ? 1 : 2;
        if (s > p->m || n > (p->m - s) / one) break;
        u32 *t = malloc((n + 1) * sizeof(*t));
        for (u32 i = 0; i < n; i++) t[i] = one == 1 ? p->r[s + i] : q16(p, s + i * 2);
        words(p, I(8), I(12), t, n, NULL, 0, NULL);
        free(t);
        break;
    }
    case 118: {
        u32 nv = q32(p, 24), nt = q32(p, 28), mode = q32(p, 32);
        size_t o = 36 + (size_t)nv * 16;
        if (nv > p->m / 16 || nt > p->m / 8 || p->look) break;
        for (u32 i = 0; i < nt; i++) {
            u32 k[3] = { q32(p, o + i * (mode == 2 ? 12 : 8)), q32(p, o + i * (mode == 2 ? 12 : 8) + 4),
                mode == 2 ? q32(p, o + i * 12 + 8) : 0 };
            float x[3], y[3];
            color c[3];
            for (int j = 0; j < 3; j++) {
                size_t q = 36 + (size_t)MIN(k[j], nv) * 16;
                at(p, I(q), I(q + 4), &x[j], &y[j]);
                c[j] = 0xFF000000 | (q16(p, q + 8) >> 8) << 16 | (q16(p, q + 10) >> 8) << 8 | q16(p, q + 12) >> 8;
            }
            struct canvas q = onto(p, d->mask);
            p_begin(&q);
            if (mode == 2) p_move(x[0], y[0]), p_line(x[1], y[1]), p_line(x[2], y[2]), p_close();
            else p_move(x[0], y[0]), p_line(x[1], y[0]), p_line(x[1], y[1]), p_line(x[0], y[1]), p_close();
            if (mode == 2) p_fill_grad(c[0], c[1], x[0], y[0], x[1], y[1]);
            else p_fill_grad(c[0], c[1], x[0], y[0], mode ? x[0] : x[1], mode ? y[1] : y[0]);
            if (d->mask) settle(p, (struct box){ 0, 0, p->W, p->H }, NULL);
            p->work += 2000;
        }
        break;
    }
    }
#undef I
}

static void emf_play(struct play *p) {
    for (size_t a = 0; a + 8 <= p->n && p->work < 6e8;) {
        u32 fn, size;
        memcpy(&fn, p->b + a, 4), memcpy(&size, p->b + a + 4, 4);
        if (size < 8 || size > p->n - a || fn == 14) return;
        p->r = p->b + a, p->m = size;
        if (fn > 1) emf_one(p, fn);
        a += size;
    }
}

// ---- from outside -------------------------------------------------------------------------------
bool meta_is(const void *d, size_t n) {
    const u8 *b = d;
    if (n > 18 && b[0] == 0x1F && b[1] == 0x8B && b[2] == 8) return n < 40u << 20;  // packed; looked at again below
    if (n > 40 && !memcmp(b, "\xD7\xCD\xC6\x9A", 4)) return true;
    if (n > 24 && (b[0] == 1 || b[0] == 2) && !b[1] && b[2] == 9 && !b[3] && !b[4] && (b[5] == 1 || b[5] == 3))
        return true;
    return n > 100 && b[0] == 1 && !b[1] && !b[2] && !b[3] && !memcmp(b + 40, " EMF", 4);
}

struct image *meta_image(const void *data, size_t n, float *wpt, float *hpt) {
    const u8 *b = data;
    if (!meta_is(b, n)) return NULL;
    if (b[0] == 0x1F) {  // a file named .wmz or .emz
        size_t h = 10, m;
        if (b[3] & 4) h += 2 + b[10] + b[11] * 256;
        for (int k = 8; k <= 16; k *= 2)
            if (b[3] & k)
                while (h < n && b[h++]) {}
        if (b[3] & 2) h += 2;
        if (h >= n) return NULL;
        void *o = tinfl_decompress_mem_to_heap(b + h, n - h, &m, 0);
        struct image *im = o && m > 18 && m < 200u << 20 && *(u8 *)o != 0x1F ? meta_image(o, m, wpt, hpt) : NULL;
        mz_free(o);
        return im;
    }
    struct play p = {
        .b = b, .n = n, .emf = b[0] == 1 && n > 100 && !memcmp(b + 40, " EMF", 4), .sx = 1, .sy = 1, .unit = 1
    };
    struct mdc d = { .wex = 1,
        .wey = 1,
        .vex = 1,
        .vey = 1,
        .m = { 1, 0, 0, 1, 0, 0 },
        .mode = 1,
        .bk = 2,
        .rop = 13,
        .dir = 1,
        .text = 0xFF000000,
        .back = 0xFFFFFFFF };
    p.d = d;
    stock(&p, 0), stock(&p, 7), stock(&p, 17);
    d = p.d;
    float w = 0, h = 0, wx = 0, wy = 0;  // in points; a WMF file: the window it begins with
    size_t from = 18;
    if (p.emf) {
        i32 v[8], dev[4];
        memcpy(v, b + 8, 32), memcpy(dev, b + 72, 16);
        w = ((float)v[6] - v[4]) * .01f / 25.4f * 72, h = ((float)v[7] - v[5]) * .01f / 25.4f * 72;
        if (dev[0] > 0 && dev[1] > 0 && dev[2] > 0 && dev[3] > 0 && w > 0 && h > 0) {
            float kx = dev[0] / (dev[2] * 100.f), ky = dev[1] / (dev[3] * 100.f);
            p.ox = v[4] * kx, p.oy = v[5] * ky;
            wx = ((float)v[6] - v[4]) * kx, wy = ((float)v[7] - v[5]) * ky;
        } else {
            p.ox = v[0], p.oy = v[1], wx = (float)v[2] - v[0] + 1, wy = (float)v[3] - v[1] + 1;
            w = wx * .75f, h = wy * .75f;
        }
    } else {
        if (b[0] == 0xD7) {
            i16 v[5];
            memcpy(v, b + 6, 10);
            u16 inch = v[4];
            from = 40;
            d.wox = v[0], d.woy = v[1], d.wex = wx = v[2] - v[0], d.wey = wy = v[3] - v[1];
            w = fabsf(wx) * 72 / (inch ? inch : 1440), h = fabsf(wy) * 72 / (inch ? inch : 1440);
        } else {
            for (size_t a = from; a + 10 <= n && (!wx || !wy);) {  // its first window
                u32 size;
                memcpy(&size, b + a, 4);
                if (size < 3 || size > (n - a) / 2) break;
                if (b[a + 4] == 0x0C && b[a + 5] == 2)
                    wy = (i16)(b[a + 6] | b[a + 7] << 8), wx = (i16)(b[a + 8] | b[a + 9] << 8);
                a += (size_t)size * 2;
            }
            if (wx && wy) d.wex = wx, d.wey = wy;
        }
        if (!wx || !wy) {
            p.look = true;
            p.W = p.H = 1000;
            p.d = d;
            p.x0 = p.y0 = 1e9f, p.x1 = p.y1 = -1e9f;
            wmf_play(&p, from);
            if (p.x1 <= p.x0 || p.y1 <= p.y0) goto out;
            d.wox = p.x0, d.woy = p.y0, d.wex = wx = p.x1 - p.x0, d.wey = wy = p.y1 - p.y0;
            for (int i = 0; i < p.nob; i++) obj_drop(&p.ob[i]);
            p.nob = p.npa = p.ns = 0, p.look = false, p.work = 0;
        }
        wx = fabsf(wx), wy = fabsf(wy);
        if (!w || !h) {  // it does not say how large it is
            float k = 288 / MAX(wx, wy);
            w = wx * k, h = wy * k;
        }
    }
    if (!(wx > 0 && wy > 0 && w > 0 && h > 0) || w / h > 400 || h / w > 400) goto out;
    float big = CLAMP(MAX(w, h) * 2.5f, 420, 1400) / MAX(w, h);
    p.W = MAX(1, lroundf(w * big)), p.H = MAX(1, lroundf(h * big));
    p.unit = big * .75f;
    if (p.emf) p.sx = p.W / wx, p.sy = p.H / wy;
    if (!(p.im = image_new(p.W, p.H))) goto out;
    p.c = image_canvas(p.im, 1);
    p.d = d;
    p.d.clip = (struct box){ 0, 0, p.W, p.H };
    if (p.emf) emf_play(&p);
    else wmf_play(&p, from);
    if (wpt) *wpt = w, *hpt = h;
out:
    while (p.ns) dc_back(&p, -1);
    mask_drop(&p.d.mask);
    for (int i = 0; i < p.nob; i++) obj_drop(&p.ob[i]);
    free(p.ob), free(p.pa);
    image_free(p.lay);
    return p.im;
}

bool meta_more(const void *d, size_t n, int *w, int *h, struct image **m) {
    if (!meta_is(d, n)) return false;
    struct image *im = meta_image(d, n, NULL, NULL);
    if (!im) return false;
    *w = im->w, *h = im->h;
    if (m) *m = im;
    else image_free(im);
    return true;
}

u8 *meta_png(const void *data, size_t n, size_t *m, float *wpt, float *hpt) {
    struct image *im = meta_image(data, n, wpt, hpt);
    return im ? png_of(im, m) : NULL;
}
