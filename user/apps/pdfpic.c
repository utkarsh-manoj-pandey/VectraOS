// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures of PDF files, see pdfpaint.h. They are read row by row and made smaller or larger on the way, so that even a
// scanned page of 40 MB needs only some rows in memory. Where the reading stopped is kept for the next band of the
// page.
#include "pdfpaint.h"
#include <sys/mman.h>

// ---- from the file to 8 bits a colour
// -------------------------------------------------------------------------------------
struct pix {
    struct source s;
    struct flow *f;
    struct pixin *jpg;
    struct source *in;
    void *map;
    size_t mapn;
    u8 *own, *line, *vals;
    const u8 *alpha;  // opacity that came with the picture
    int sees;         // colours without it
    int comps, bpc, plain;
    size_t stride;
    struct cspace *cs;
    bool same;       // the numbers need no change
    u8 lut[4][256];  // of each colour
    u8 (*rgb)[3];    // one number: the colour
    float dec[2 * FN_IN];
    int key[2 * FN_IN];
    bool keyed;
    u8 last[FN_IN], last_rgb[3];
};

static bool pix_values(struct pix *p, u8 *v) {  // one number for each colour, as in the file
    int n = p->s.w * p->comps;
    if (p->jpg) return pixin_raw(p->jpg, v, p->plain);
    if (p->in) return p->in->row(p->in, v);
    u8 *l = p->bpc == 8 ? v : p->line;
    int got = flow_all(p->f, l, p->stride);
    if (got <= 0) return false;
    if (got < (int)p->stride) memset(l + got, 0, p->stride - got);
    switch (p->bpc) {
    case 16:
        for (int i = 0; i < n; i++) v[i] = l[i * 2];
        break;
    case 4:
        for (int i = 0; i < n; i++) v[i] = l[i >> 1] >> (i & 1 ? 0 : 4) & 15;
        break;
    case 2:
        for (int i = 0; i < n; i++) v[i] = l[i >> 2] >> (6 - 2 * (i & 3)) & 3;
        break;
    case 1: {
        int i = 0;
        for (; i + 8 <= n; i += 8) {
            // the eight bits of a byte into eight bytes
            u64 x = (l[i >> 3] * 0x8040201008040201ull >> 7) & 0x0101010101010101ull;
            memcpy(v + i, &x, 8);
        }
        for (; i < n; i++) v[i] = l[i >> 3] >> (7 - (i & 7)) & 1;
        break;
    }
    }
    return true;
}

static void pix_color(struct pix *p, const u8 *v, u8 *o) {  // any colour space, one pixel
    float c[FN_OUT] = { 0 };
    int most = p->bpc >= 8 ? 255 : (1 << p->bpc) - 1;
    for (int k = 0; k < p->comps && k < FN_IN; k++)
        c[k] = p->dec[k * 2] + v[k] * (p->dec[k * 2 + 1] - p->dec[k * 2]) / most;
    u32 q = cs_rgb(p->cs, c);
    o[0] = q >> 16, o[1] = q >> 8, o[2] = q;
}

static bool pix_plain(struct pix *p, u8 *out) {
    int w = p->s.w, n = p->comps;
    u8 *v = p->same ? out : p->vals;
    if (!pix_values(p, v)) return false;
    if (p->same) return true;
    if (p->keyed) {
        for (int x = 0; x < w; x++, v += n, out += 4) {
            bool hide = true;
            for (int k = 0; k < n; k++) hide &= v[k] >= p->key[k * 2] && v[k] <= p->key[k * 2 + 1];
            if (hide) memset(out, 0, 4);
            else if (p->rgb) memcpy(out, p->rgb[v[0]], 3), out[3] = 255;
            else pix_color(p, v, out), out[3] = 255;
        }
        return true;
    }
    if (p->rgb) {
        for (int x = 0; x < w; x++, out += 3) memcpy(out, p->rgb[v[x]], 3);
        return true;
    }
    if (p->cs->kind >= CS_LAB) {
        for (int x = 0; x < w; x++, v += n, out += 3) {
            if (memcmp(v, p->last, n)) memcpy(p->last, v, n), pix_color(p, v, p->last_rgb);
            memcpy(out, p->last_rgb, 3);
        }
        return true;
    }
    if (n == 1)
        for (int x = 0; x < w; x++) out[x] = p->lut[0][v[x]];
    else
        for (int x = 0; x < w; x++, v += n, out += n)
            for (int k = 0; k < n; k++) out[k] = p->lut[k][v[k]];
    return true;
}

static bool pix_row(struct source *s, u8 *out) {
    struct pix *p = (void *)s;
    if (!pix_plain(p, out)) return false;
    if (p->alpha && s->alpha && !p->keyed)  // from the end, so that there is room
        for (int x = s->w - 1, k = p->sees; x >= 0; x--) {
            u8 c[4] = { out[x * k], out[x * k + (k > 1)], out[x * k + (k > 1) * 2], p->alpha[x] };
            for (int i = 0; i < 3; i++) c[i] = (c[i] * c[3] + 127) / 255;
            memcpy(out + x * 4, c, 4);
        }
    return true;
}

static void pix_close(struct source *s) {
    struct pix *p = (void *)s;
    flow_close(p->f), pixin_close(p->jpg), src_close(p->in);
    if (p->map) munmap(p->map, p->mapn);
    free(p->own), free(p->line), free(p->vals), free(p->rgb);
}

void src_close(struct source *s) {
    if (!s) return;
    if (s->close) s->close(s);
    free(s);
}

static const struct obj *either(struct pdfin *d, const struct obj *o, const char *a, const char *b) {
    const struct obj *v = pd_get(d, o, a);
    return v->t == O_NULL ? pd_get(d, o, b) : v;
}

bool pic_size(struct pdfin *d, const struct obj *o, int *w, int *h) {
    *w = pd_int(either(d, o, "Width", "W"), 0), *h = pd_int(either(d, o, "Height", "H"), 0);
    return *w > 0 && *h > 0 && *w <= 1 << 20 && *h <= 1 << 20;
}

// the bytes of a stream that needs no other filter lie in the file as they are
static const u8 *straight(struct pdfin *d, struct pix *p, const struct obj *o, size_t *n) {
    const struct obj *f = either(d, o, "Filter", "F");
    struct ostream *s = o->st;
    if (s->mem && (f->t == O_NAME || f->n == 1)) return *n = s->len, s->mem;
    if (!s->mem && !d->cr && (f->t == O_NAME || f->n == 1) && s->at >= 0 && s->at < d->size && s->len > 0) {
        i64 from = s->at & ~4095ll, to = MIN(s->at + (i64)s->len, d->size);
        void *m = mmap(NULL, to - from, PROT_READ, MAP_PRIVATE, d->fd, from);
        if (m != MAP_FAILED) return p->map = m, p->mapn = to - from, *n = to - s->at, (u8 *)m + (s->at - from);
    }
    struct flow *q = pd_flow(d, o, &(const char *){ 0 }, NULL);
    size_t cap = MIN(s->len + 1024, (size_t)256 << 20), k = 0;
    if (!q || !(p->own = malloc(cap))) return flow_close(q), NULL;
    for (;;) {
        int r = flow_all(q, p->own + k, MIN(cap - k, (size_t)1 << 20));
        k += r;
        if (r <= 0 || cap >= (size_t)512 << 20) break;
        if (k == cap) {
            u8 *t = realloc(p->own, cap *= 2);
            if (!t) break;
            p->own = t;
        }
    }
    flow_close(q);
    return *n = k, p->own;
}

struct source *src_open(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o,
    const struct obj *res, int small, bool mask) {
    struct pix *p = calloc(1, sizeof(*p));
    const char *codec = NULL;
    const struct obj *parms;
    if (!p) abort();
    p->s.row = pix_row, p->s.close = pix_close;
    bool sized = pic_size(d, o, &p->s.w, &p->s.h),
         stencil = either(d, o, "ImageMask", "IM")->v && either(d, o, "ImageMask", "IM")->t == O_BOOL;
    const struct obj *raw = pd_raw(o, "ColorSpace");
    if (raw->t == O_NULL) raw = pd_raw(o, "CS");
    p->cs = raw->t == O_NULL ? NULL : cs_load(d, m, cache, raw, res, 0);
    if (p->cs && p->cs->kind == CS_PATTERN) p->cs = NULL;
    p->bpc = pd_int(either(d, o, "BitsPerComponent", "BPC"), stencil ? 1 : 8);
    if (stencil) p->bpc = 1, p->cs = NULL;
    if (p->bpc != 1 && p->bpc != 2 && p->bpc != 4 && p->bpc != 16) p->bpc = 8;
    p->comps = stencil ? 1 : p->cs ? p->cs->n : 0;
    p->f = pd_flow(d, o, &codec, &parms);
    if (!p->f || !sized) goto bad;
    if (codec && !strcmp(codec, "DCTDecode")) {
        size_t n;
        flow_close(p->f), p->f = NULL;
        const u8 *b = straight(d, p, o, &n);
        size_t skip = 0;
        while (b && skip + 2 < n && skip < 1024 && !(b[skip] == 0xFF && b[skip + 1] == 0xD8)) skip++;
        if (!b || !(p->jpg = pixin_open(b + skip, n - skip, small)) || !pixin_parts(p->jpg)) goto bad;
        p->s.w = pixin_w(p->jpg), p->s.h = pixin_h(p->jpg), p->bpc = 8;
        p->plain = pd_int(pd_get(d, parms, "ColorTransform"), -1);
        p->plain = p->plain < 0 ? -1 : !p->plain;
        int c = pixin_parts(p->jpg);
        if (!p->cs || p->cs->n != c) p->cs = cs_plain(c);
        p->comps = c;
    } else if (codec) {
        if (!strcmp(codec, "CCITTFaxDecode"))
            p->in = fax_open(d, p->f, parms, p->s.h), p->f = NULL;  // it belongs to the decoder now
        else {
            size_t n;
            flow_close(p->f), p->f = NULL;
            const u8 *b = straight(d, p, o, &n);
            if (!b) goto bad;
            if (!strcmp(codec, "JBIG2Decode")) {
                p->in = jbig2_open(d, b, n, parms);
                if (p->map) munmap(p->map, p->mapn), p->map = NULL;
                free(p->own), p->own = NULL;
            } else
                p->in = jpx_open(d, b, n, small,
                    !p->cs                        ? 0
                        : p->cs->kind == CS_INDEX ? 2
                                                  : 1,
                    pd_int(pd_get(d, o, "SMaskInData"), 0) == 1 && !mask ? &p->alpha : NULL);
        }
        if (!p->in) goto bad;
        if (*codec == 'J' && codec[1] == 'P') {
            p->bpc = 8, p->s.w = p->in->w, p->s.h = p->in->h;
            if (!p->cs || p->cs->n != p->in->n) p->cs = cs_plain(p->in->n);
            p->comps = p->in->n;
        } else p->bpc = 1, p->comps = 1;
    }
    if (!p->comps) p->comps = 1;
    if (!p->cs) p->cs = cs_plain(p->comps);
    if (p->comps > FN_IN) goto bad;
    p->stride = ((size_t)p->s.w * p->comps * p->bpc + 7) / 8;
    // what the numbers mean
    int most = p->bpc >= 8 ? 255 : (1 << p->bpc) - 1;
    const struct obj *dec = either(d, o, "Decode", "D");
    bool index = p->cs->kind == CS_INDEX;
    for (int k = 0; k < p->comps; k++) {
        p->dec[k * 2] = 0, p->dec[k * 2 + 1] = index ? most : 1;
        if (p->cs->kind == CS_LAB)
            p->dec[k * 2] = k ? p->cs->range[k * 2 - 2] : 0, p->dec[k * 2 + 1] = k ? p->cs->range[k * 2 - 1] : 100;
    }
    float v[2 * FN_IN];
    if (pd_floats(d, dec, v, 2 * p->comps) == 2 * p->comps) memcpy(p->dec, v, 2 * p->comps * sizeof(float));
    if (index && dec->t == O_ARR && p->dec[1] == 1 && most > 1 && p->dec[0] == 0) p->dec[1] = most;  // a common mistake
    const struct obj *key = pd_get(d, o, "Mask");
    if (key->t == O_ARR && key->n >= 2 * p->comps && !stencil && !mask) {
        p->keyed = true;
        for (int k = 0; k < 2 * p->comps; k++) {
            p->key[k] = pd_int(pd_at(d, key, k), 0);
            if (p->bpc == 16) p->key[k] >>= 8;
        }
    }
    p->s.n = p->comps;
    if (index || (p->comps == 1 && p->cs->kind != CS_GRAY) || (p->keyed && p->comps == 1)) {
        p->rgb = calloc(256, 3);
        if (!p->rgb) goto bad;
        for (int i = 0; i <= most; i++) pix_color(p, &(u8){ i }, p->rgb[i]);
        p->s.n = 3;
    } else if (p->cs->kind >= CS_LAB) {
        p->s.n = 3;
        u8 z[FN_IN] = { 0 };
        pix_color(p, z, p->last_rgb);
    } else {
        p->same = p->bpc >= 8;
        for (int k = 0; k < p->comps; k++) {
            if (p->dec[k * 2] != 0 || p->dec[k * 2 + 1] != 1) p->same = false;
            for (int i = 0; i <= most; i++)
                p->lut[k][i] = clampf(p->dec[k * 2] + i * (p->dec[k * 2 + 1] - p->dec[k * 2]) / most, 0, 1) * 255 + .5f;
        }
        if (stencil) {  // 0 is painted, 1 is not
            bool turn = p->dec[0] > p->dec[1];
            p->lut[0][0] = turn ? 0 : 255, p->lut[0][1] = turn ? 255 : 0;
        }
    }
    if (p->keyed) p->s.n = 4, p->s.alpha = true, p->same = false;
    else if (p->alpha && (p->s.n == 1 || p->s.n == 3)) p->sees = p->s.n, p->s.n = 4, p->s.alpha = true;
    if (p->bpc != 8 || p->same) p->line = malloc(p->stride + 16);
    p->vals = p->same ? NULL : malloc((size_t)p->s.w * p->comps + 16);
    if ((p->bpc != 8 && !p->line) || (!p->same && !p->vals)) goto bad;
    return &p->s;
bad:
    src_close(&p->s);
    return NULL;
}

// ---- larger and smaller
// ---------------------------------------------------------------------------------------------------
static void columns(struct pcursor *c) {  // which pixels of the file make a pixel of the page
    int dw = c->x1 - c->x0, w = c->s->w;
    c->col = calloc(dw, sizeof(*c->col)), c->norm = calloc(dw, sizeof(float));
    if (!c->col || !c->norm) abort();
    for (int i = 0; i < dw; i++) {
        double x = c->x0 + i - c->fx, u0 = x * c->sw, u1 = (x + 1) * c->sw;
        if (c->soft && c->sw < 1) {
            double u = CLAMP((x + .5) * c->sw - .5, 0, w - 1);
            int a = MIN((int)u, w - 1);
            c->col[i] = (struct cspan){ a, MIN(a + 1, w - 1), 256 - lrint((u - a) * 256), lrint((u - a) * 256) };
            c->norm[i] = 1;
            continue;
        }
        double full = u1 - u0;
        u0 = CLAMP(u0, 0, w), u1 = CLAMP(u1, 0, w);
        if (!(u1 - u0 > 1e-9)) {  // outside
            int a = CLAMP((int)u0, 0, w - 1);
            c->col[i] = (struct cspan){ a, a, 0, 0 };
            if (!c->mask) c->col[i].wa = 256, c->norm[i] = 1;
            continue;
        }
        int a = MIN((int)u0, w - 1), b = MIN((int)ceil(u1) - 1, w - 1);
        if (b < a) b = a;
        c->col[i].a = a, c->col[i].b = b;
        c->col[i].wa = a == b ? lrint((u1 - u0) * 256) : lrint((a + 1 - u0) * 256),
        c->col[i].wb = a == b ? 0 : lrint((u1 - b) * 256);
        double all = c->col[i].wa + c->col[i].wb + MAX(0, b - a - 1) * 256.;
        if (all <= 0) c->col[i].wa = 256, all = 256;
        c->norm[i] = 256 / all * (c->mask ? (u1 - u0) / full : 1);
    }
}

static void across(struct pcursor *c, const u8 *in, u16 *out) {  // one row, 8 bits behind the point
    int dw = c->x1 - c->x0, n = c->n;
    if (c->soft && c->sw < 1) {
        for (int i = 0; i < dw; i++, out += n) {
            const struct cspan *q = &c->col[i];
            const u8 *a = in + (size_t)q->a * n, *b = in + (size_t)q->b * n;
            for (int k = 0; k < n; k++) out[k] = a[k] * q->wa + b[k] * q->wb;
        }
        return;
    }
    if (n == 1) {
        for (int i = 0; i < dw; i++) {
            const struct cspan *q = &c->col[i];
            u32 v = in[q->a] * q->wa, t = 0;
            for (int x = q->a + 1; x < q->b; x++) t += in[x];
            if (q->b > q->a) v += in[q->b] * q->wb + t * 256;
            out[i] = MIN(v * c->norm[i], 65280.f);
        }
        return;
    }
    for (int i = 0; i < dw; i++, out += n) {
        const struct cspan *q = &c->col[i];
        const u8 *a = in + (size_t)q->a * n;
        u32 t[4] = { 0 };
        for (const u8 *p = a + n, *e = in + (size_t)q->b * n; p < e; p += n)
            for (int k = 0; k < n; k++) t[k] += p[k];
        for (int k = 0; k < n; k++) {
            u32 v = a[k] * q->wa + t[k] * 256;
            if (q->b > q->a) v += in[(size_t)q->b * n + k] * q->wb;
            out[k] = MIN(v * c->norm[i], 65280.f);
        }
    }
}

static void next_row(struct pcursor *c, bool wanted) {  // the next one of the file into now
    u16 *t = c->was;
    c->was = c->now, c->now = t;
    c->at++;
    if (!c->done && !c->s->row(c->s, c->line)) c->done = true;
    if (c->done) memset(c->now, c->mask || c->alpha ? 0 : c->n == 4 ? 0 : 0xFF, (size_t)(c->x1 - c->x0) * c->n * 2);
    else if (wanted) across(c, c->line, c->now);
}

static bool up_row(struct pcursor *c, int y, u8 *out) {
    int n = (c->x1 - c->x0) * c->n, h = c->s->h;
    if (c->soft && c->sh < 1) {
        double v = CLAMP((y + .5 - c->fy) * c->sh - .5, 0, h - 1);
        int k = v, f = lrint((v - k) * 256), z = MIN(k + 1, h - 1);
        if (z < c->at) return false;
        while (c->at < z) next_row(c, c->at + 1 >= k);
        const u16 *a = k == z ? c->now : c->was, *b = c->now;
        for (int i = 0; i < n; i++) out[i] = (a[i] * (256u - f) + b[i] * (u32)f + 32768) >> 16;
        return true;
    }
    double v0 = (y - c->fy) * c->sh, v1 = v0 + c->sh, full = c->sh;
    v0 = CLAMP(v0, 0, h), v1 = CLAMP(v1, 0, h);
    if (!(v1 - v0 > 1e-9)) {
        if (c->mask) return memset(out, 0, n), true;
        v0 = CLAMP(floor(v0), 0, h - 1), v1 = v0 + 1;
    }
    int k = MIN((int)v0, h - 1);
    if (k < c->at) return false;
    while (c->at < k) next_row(c, c->at + 1 == k);
    if (v1 <= k + 1) {  // inside of one row
        float w = c->mask ? (v1 - v0) / full : 1;
        if (w > .999f)
            for (int i = 0; i < n; i++) out[i] = (c->now[i] + 128) >> 8;
        else
            for (int i = 0; i < n; i++) out[i] = c->now[i] * w / 256 + .5f;
        return true;
    }
    memset(c->sum, 0, n * sizeof(float));
    for (;; k++) {
        float w = MIN(k + 1, v1) - MAX(k, v0);
        const u16 *a = c->now;
        float *s = c->sum;
        for (int i = 0; i < n; i++) s[i] += a[i] * w;
        if (k + 1 >= v1 || k + 1 >= h) break;
        next_row(c, true);
    }
    float w = 1 / (256 * (float)(c->mask ? full : v1 - v0));
    for (int i = 0; i < n; i++) out[i] = c->sum[i] * w + .5f;
    return true;
}

static void cursor_free(struct pcursor *c) {
    src_close(c->s);
    free(c->line), free(c->now), free(c->was), free(c->sum), free(c->col), free(c->norm), free(c->px), free(c);
}

// A large picture that is on the page a second time is kept in twice the size it has there, so that a small sign drawn
// from millions of pixels again and again is read twice only.
struct kept {
    struct kept *next;
    int num, w, h, n;
    bool mask, alpha;
    u8 *px;  // NULL: seen once
};

void pd_cursors_free(struct pdfin *d) {
    for (struct pcursor *c = d->cursors, *n; c; c = n) n = c->next, cursor_free(c);
    d->cursors = NULL;
    for (struct kept *k = d->kept, *n; k; k = n) n = k->next, free(k->px), free(k);
    d->kept = NULL;
}

static bool rows_ready(struct pcursor *c) {
    int dw = c->x1 - c->x0;
    size_t n = (size_t)dw * c->n + 8;
    c->n = c->s->n, c->alpha = c->s->alpha, c->at = -1;
    n = (size_t)dw * c->n + 8;
    c->line = malloc((size_t)c->s->w * MAX(c->s->n, 1) + 64), c->now = malloc(n * 2), c->was = malloc(n * 2),
    c->sum = malloc(n * sizeof(float));
    if (!c->line || !c->now || !c->was || !c->sum) return false;
    columns(c);
    return true;
}

static bool as_whole(
    struct pdfin *d, struct pcursor *c, int w, int h) {  // all rows at once, in the size w * h; closes the source
    c->pw = w, c->ph = h;
    c->x0 = 0, c->x1 = w, c->fx = c->fy = 0;
    c->sw = (double)c->s->w / w, c->sh = (double)c->s->h / h;
    c->soft = false;
    if (!rows_ready(c) || (size_t)w * h > 100u << 20 || !(c->px = malloc((size_t)w * h * c->n))) return false;
    for (int y = 0; y < h && !d->stop; y++) up_row(c, y, c->px + (size_t)y * w * c->n);
    src_close(c->s), c->s = NULL;
    free(c->line), free(c->now), free(c->was), free(c->sum), free(c->col), free(c->norm);
    c->line = NULL, c->now = c->was = NULL, c->sum = c->norm = NULL, c->col = NULL;
    return true;
}

struct keptrow {
    struct source s;
    const u8 *px;
    int y;
};

static bool kept_row(struct source *s, u8 *out) {
    struct keptrow *k = (void *)s;
    if (k->y >= s->h) return false;
    memcpy(out, k->px + (size_t)k->y++ * s->w * s->n, (size_t)s->w * s->n);
    return true;
}

static struct source *kept_open(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *o,
    const struct obj *res, int num, bool mask, int iw, int ih, float lx, float ly) {
    if (!num || (i64)iw * ih < 1 << 20 || !(lx > 0 && ly > 0 && lx < 4096 && ly < 4096)) return NULL;
    int w = MIN(iw, 2 * (int)ceilf(lx)), h = MIN(ih, 2 * (int)ceilf(ly));
    if ((i64)w * h > 128 << 10 || (i64)iw * ih < (i64)w * h * 8) return NULL;
    struct kept *k = d->kept;
    while (k && (k->num != num || k->mask != mask)) k = k->next;
    if (!k) {
        if (!(k = calloc(1, sizeof(*k)))) return NULL;
        k->num = num, k->mask = mask, k->next = d->kept, d->kept = k;
        return NULL;
    }
    if (!k->px) {
        struct pcursor *c = calloc(1, sizeof(*c));
        if (!c) return NULL;
        c->mask = mask;
        int small = 1;
        while (small < 8 && iw >= 2 * small * w && ih >= 2 * small * h) small *= 2;
        if ((c->s = src_open(d, m, cache, o, res, small, mask)) && as_whole(d, c, MIN(w, c->s->w), MIN(h, c->s->h)) &&
            !d->stop)
            k->px = c->px, c->px = NULL, k->w = c->pw, k->h = c->ph, k->n = c->n, k->alpha = c->alpha;
        cursor_free(c);
        if (!k->px) return NULL;
    }
    if (k->w < MIN(iw, lx * 1.5f) || k->h < MIN(ih, ly * 1.5f)) return NULL;  // this one is larger
    struct keptrow *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->s = (struct source){ k->w, k->h, k->n, k->alpha, kept_row, NULL };
    r->px = k->px;
    return &r->s;
}

struct pcursor *pic_open(struct pdfin *d, struct mem *m, struct cspace **cache, const struct obj *res,
    const struct obj *o, int num, const float *mat, bool mask) {
    if (num)
        for (struct pcursor **p = &d->cursors; *p; p = &(*p)->next)
            if ((*p)->num == num && (*p)->mask == mask && !memcmp((*p)->m, mat, 6 * sizeof(float))) {
                struct pcursor *c = *p;
                *p = c->next, c->next = NULL;
                return c;
            }
    int iw, ih;
    if (!pic_size(d, o, &iw, &ih)) return NULL;
    struct pcursor *c = calloc(1, sizeof(*c));
    if (!c) abort();
    memcpy(c->m, mat, sizeof(c->m));
    c->num = num, c->mask = mask;
    float box[4], lx = hypotf(mat[0], mat[1]), ly = hypotf(mat[2], mat[3]);
    mat_box(mat, (float[]){ 0, 0, 1, 1 }, box);
    if (!(box[0] > -1e6f && box[1] > -1e6f && box[2] < 1e6f && box[3] < 1e6f)) goto bad;
    bool up = fabsf(mat[1]) < 1e-3f && fabsf(mat[2]) < 1e-3f && mat[3] < 0;
    float slack = mask ? 1e-3f : .02f;
    c->x0 = floorf(box[0] + slack), c->y0 = floorf(box[1] + slack);
    c->x1 = MAX(c->x0 + 1, (int)ceilf(box[2] - slack)), c->y1 = MAX(c->y0 + 1, (int)ceilf(box[3] - slack));
    int small = 1;
    while (small < 8 && iw >= 2 * small * lx * .95f && ih >= 2 * small * ly * .95f) small *= 2;
    const struct obj *ip = either(d, o, "Interpolate", "I");
    if (!(c->s = kept_open(d, m, cache, o, res, num, mask, iw, ih, lx, ly)) &&
        !(c->s = src_open(d, m, cache, o, res, small, mask)))
        goto bad;
    // pixels of the file that are large on the page keep their corners
    c->soft = (ip->t == O_BOOL && ip->v) || lx < 4 * iw || ly < 4 * ih;
    if (mask && c->s->n == 1 && either(d, o, "ImageMask", "IM")->t == O_BOOL) c->soft = false;
    if (up) {
        if (c->x1 - c->x0 > 30000) goto bad;
        c->flip = mat[0] < 0;
        c->fx = box[0], c->fy = box[1];
        c->sw = c->s->w / MAX(box[2] - box[0], 1e-3), c->sh = c->s->h / MAX(box[3] - box[1], 1e-3);
        if (box[2] - box[0] < 1 && !mask) c->fx = c->x0, c->sw = c->s->w;  // very thin ones fill a pixel
        if (box[3] - box[1] < 1 && !mask) c->fy = c->y0, c->sh = c->s->h;
        if (!rows_ready(c)) goto bad;
        return c;
    }
    // turned: first as a whole, not larger than it will be seen
    int X0 = c->x0, Y0 = c->y0, X1 = c->x1, Y1 = c->y1;
    bool soft = c->soft;
    if (!as_whole(d, c, CLAMP((int)ceilf(lx - .01f), 1, c->s->w), CLAMP((int)ceilf(ly - .01f), 1, c->s->h))) goto bad;
    c->soft = soft, c->turned = true, c->done = false;
    c->x0 = X0, c->y0 = Y0, c->x1 = X1, c->y1 = Y1;
    float a[6] = { 1.f / c->pw, 0, 0, -1.f / c->ph, 0, 1 };  // pixels of the picture -> unit square
    mat_mul(a, a, mat);
    if (!mat_inv(c->inv, a)) goto bad;
    return c;
bad:
    cursor_free(c);
    return NULL;
}

bool pic_row(struct pcursor *c, int y, u8 *out) {
    int w = c->x1 - c->x0, n = c->n;
    if (y < c->y0 || y >= c->y1) return false;
    if (!c->turned) {
        if (!up_row(c, y, out)) return false;
        if (c->flip)
            for (int a = 0, b = w - 1; a < b; a++, b--)
                for (int k = 0; k < n; k++) {
                    u8 t = out[a * n + k];
                    out[a * n + k] = out[b * n + k], out[b * n + k] = t;
                }
        return true;
    }
    float u, v, du = c->inv[0], dv = c->inv[1];
    mat_pt(c->inv, c->x0 + .5f, y + .5f, &u, &v);
    bool square = (fabsf(du) < 1e-4f || fabsf(dv) < 1e-4f) && fabsf(fabsf(du) + fabsf(dv) - 1) < .02f;  // one to one
    size_t st = (size_t)c->pw * n;
    for (int x = 0; x < w; x++, u += du, v += dv, out += n) {
        if (c->soft && !square) {
            float a = clampf(u - .5f, 0, c->pw - 1), b = clampf(v - .5f, 0, c->ph - 1);
            int i = a, j = b, fx = (a - i) * 256, fy = (b - j) * 256;
            const u8 *p = c->px + j * st + (size_t)i * n, *r = p + (i + 1 < c->pw ? n : 0),
                     *q = p + (j + 1 < c->ph ? st : 0), *s = q + (r - p);
            for (int k = 0; k < n; k++)
                out[k] =
                    ((p[k] * (256 - fx) + r[k] * fx) * (256 - fy) + (q[k] * (256 - fx) + s[k] * fx) * fy + 32768) >> 16;
        } else
            memcpy(out,
                c->px + (size_t)CLAMP((int)floorf(v), 0, c->ph - 1) * st +
                    (size_t)CLAMP((int)floorf(u), 0, c->pw - 1) * n,
                n);
    }
    return true;
}

void pic_done(struct pdfin *d, struct pcursor *c, int bottom) {
    if (!c->num || c->y1 <= bottom) {
        cursor_free(c);
        return;
    }
    c->next = d->cursors, d->cursors = c;
    int k = 0;
    for (struct pcursor **p = &d->cursors; *p;) {
        if (++k > 24 || (*p)->y1 <= bottom) {
            struct pcursor *t = *p;
            *p = t->next;
            cursor_free(t);
        } else p = &(*p)->next;
    }
}
