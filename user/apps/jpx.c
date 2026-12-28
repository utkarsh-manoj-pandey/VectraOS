// SPDX-License-Identifier: GPL-3.0-or-later
// JPEG 2000 pictures (ISO 15444-1), see pdfpaint.h. Rows come out one after the other: of every step of the wavelet
// only a few rows lie in memory, and one row of code blocks of every band, so a page of a scanner needs some MB and not
// 100.
#include "mq.h"
#include "pdfpaint.h"

enum { COMPS = 16, K_BANDS = 97 };

struct rd {
    const u8 *p, *e;
};
static u32 be(struct rd *r, int n) {  // zeros behind the end
    u32 v = 0;
    while (n--) v = v << 8 | (r->p < r->e ? *r->p++ : 0);
    return v;
}
static i64 up_div(i64 a, i64 b) { return (a + b - 1) / b; }
static i64 up_shift(i64 a, int s) { return (a + (1ll << s) - 1) >> s; }

struct coding {  // of one colour
    u8 levels, cw, ch, style, pp[33], qstyle, guard, roi, eps[K_BANDS];
    u16 mant[K_BANDS];
    bool rev, own, qown;  // no loss; own: not the values for all colours
};
struct order {
    int r0, r1, c0, c1, l1, kind;
};
struct param {
    int kind, layers;
    bool mct;
    struct coding c[COMPS];
    struct order *poc;
    int npoc;
};

struct piece {  // bytes of a code block that came in one packet
    struct piece *next;
    const u8 *p;
    u32 n;
    u8 passes;
    bool last;  // the arithmetic code ends here
};
struct cblk {
    struct piece *first, *end;
    u8 zeros, len, inseg, segmax;
    bool seen;
};
struct band {
    int x0, y0, x1, y1, kind;    // kind: 0 LL, 1 HL, 2 LH, 3 HH
    int gx, gy, nx, ny, cw, ch;  // the grid of code blocks
    struct cblk *cb;
    int bits, row, top;  // row: of code blocks, that lies in buf
    float step;
    void *buf;
    bool wide;
    const struct coding *q;
};
struct node {
    u16 low, val;
};
struct prec {
    int key[5], x, y, k;
    int comp, res, layer;
    struct {
        int x, y, w, h;  // code blocks
        struct node *in, *zero;
    } b[3];
};
struct res {
    int x0, y0, x1, y1, nb;
    struct band b[3];
};
struct level {  // makes the rows of one resolution
    struct level *down;
    int x0, x1, y0, y1, next, out;
    bool rev;
    struct band *b;
    void *ring, *lo, *hi;
};
struct tcomp {
    int x0, y0, x1, y1;  // at the size that is wanted
    struct res *res;
    struct level *top;
    void *now;
};
struct tile {
    bool ok, mct, packed;
    struct tcomp c[COMPS];
    struct param pm;
    struct rd *part, head;
    int npart, at;
    struct prec **pr;
    int npr;
    void *mix;  // three rows
};

struct hb {  // bits with one left out after 0xFF
    const u8 *p, *e;
    u32 v;
    int n;
    bool over;
};
struct t1 {
    struct mq q;
    struct hb raw;
    u8 cx[19];
    int w, h, st, kind;
    bool causal;
    u16 fl[6300];
    u32 v[4096];
};

struct jpx {
    struct source s;
    struct pdfin *d;
    i64 X0, Y0, X1, Y1, TX, TY, TW, TH;
    int ntx, nty, nc, small;
    struct {
        u8 prec, dx, dy;
        bool sign, used;
        int x0, y0, w, h, next;
        u8 *line;
    } c[COMPS];
    struct param pm;
    struct part {
        u32 tile;
        const u8 *p, *e;
    } *part;
    int npart;
    struct rd *ppm;  // packet heads of all tile parts, when they stand in front
    struct mem keep, m, pm_;
    struct tile *tile;
    int ty, y;
    bool group;
    struct t1 *t1;
    u8 *tmp;
    size_t ntmp;
    // from the file around the picture
    int nch, colors, what, space;
    struct {
        u8 comp;
        i16 col;
        u8 kind;  // 0 colour, 1 opacity
        u16 to;
    } ch[COMPS];
    u8 *pal, *alpha;
    int npal, ncol, chan[COMPS];
};

// ---- one code block
// -----------------------------------------------------------------------------------------------------------
enum {
    F_NE = 1,
    F_SE = 2,
    F_SW = 4,
    F_NW = 8,
    F_N = 16,
    F_E = 32,
    F_S = 64,
    F_W = 128,
    F_NEAR = 255,
    F_NEG_N = 256,
    F_NEG_E = 512,
    F_NEG_S = 1024,
    F_NEG_W = 2048,
    F_SIG = 4096,
    F_FINE = 8192,
    F_SEEN = 16384,
    F_BELOW = F_SE | F_S | F_SW | F_NEG_S
};
static u8 ZC[4][256], SC[256];

static void tables(void) {
    if (SC[0]) return;
    for (int k = 0; k < 4; k++)
        for (int f = 0; f < 256; f++) {
            int h = !!(f & F_E) + !!(f & F_W), v = !!(f & F_N) + !!(f & F_S),
                d = !!(f & F_NE) + !!(f & F_SE) + !!(f & F_SW) + !!(f & F_NW), n;
            if (k == 1) n = h, h = v, v = n;
            if (k == 3) n = d >= 3 ? 8 : d == 2 ? h + v ? 7 : 6 : d == 1 ? 3 + MIN(h + v, 2) : MIN(h + v, 2);
            else n = h == 2 ? 8 : h == 1 ? v ? 7 : d ? 6 : 5 : v ? 2 + v : MIN(d, 2);
            ZC[k][f] = n;
        }
    for (int f = 255; f >= 0; f--) {  // low: north east south west; high: their signs
#define SIDE(k) (f >> k & 1 ? f >> (k + 4) & 1 ? -1 : 1 : 0)
        int v = CLAMP(SIDE(0) + SIDE(2), -1, 1), h = CLAMP(SIDE(1) + SIDE(3), -1, 1), turn = h < 0 || (!h && v < 0);
#undef SIDE
        if (turn) h = -h, v = -v;
        SC[f] = (h ? 12 + v : 9 + v) | turn << 7;
    }
}

static inline int hbit(struct hb *b, int behind) {
    if (!b->n) {
        bool ff = b->v == 0xFF;
        if (b->p < b->e) b->v = *b->p++, b->n = ff ? 7 : 8;
        else b->over = true, b->v = behind, b->n = 8;
    }
    return b->v >> --b->n & 1;
}

static inline void born(struct t1 *t, u16 *f, u32 *v, int fl, int bp, bool raw) {  // a number is no longer 0
    int s, st = t->st;
    if (raw) s = hbit(&t->raw, 0xFF);
    else {
        u8 q = SC[fl >> 4 & 255];
        s = mq_bit(&t->q, &t->cx[q & 31]) ^ q >> 7;
    }
    *v = 3u << bp | (u32)s << 31;
    f[-st - 1] |= F_SE, f[-st] |= F_S | (s ? F_NEG_S : 0), f[-st + 1] |= F_SW;
    f[-1] |= F_E | (s ? F_NEG_E : 0), f[1] |= F_W | (s ? F_NEG_W : 0), f[0] |= F_SIG;
    f[st - 1] |= F_NE, f[st] |= F_N | (s ? F_NEG_N : 0), f[st + 1] |= F_NW;
}

static void pass_near(struct t1 *t, int bp, bool raw) {  // those with neighbours
    const u8 *zc = ZC[t->kind];
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++) {
            u16 *f = &t->fl[(y0 + 1) * t->st + x + 1];
            for (int y = y0; y < MIN(y0 + 4, t->h); y++, f += t->st) {
                int fl = t->causal && y == y0 + 3 ? *f & ~F_BELOW : *f;
                if (!(fl & F_NEAR) || fl & F_SIG) continue;
                if (raw ? hbit(&t->raw, 0xFF) : mq_bit(&t->q, &t->cx[zc[fl & F_NEAR]]))
                    born(t, f, &t->v[y * t->w + x], fl, bp, raw);
                *f |= F_SEEN;
            }
        }
}
static void pass_fine(struct t1 *t, int bp, bool raw) {  // one more bit of those that are there
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++) {
            u16 *f = &t->fl[(y0 + 1) * t->st + x + 1];
            for (int y = y0; y < MIN(y0 + 4, t->h); y++, f += t->st) {
                int fl = t->causal && y == y0 + 3 ? *f & ~F_BELOW : *f;
                if ((fl & (F_SIG | F_SEEN)) != F_SIG) continue;
                int b = raw ? hbit(&t->raw, 0xFF) : mq_bit(&t->q, &t->cx[fl & F_FINE ? 16 : fl & F_NEAR ? 15 : 14]);
                u32 *v = &t->v[y * t->w + x];
                *v = (*v ^ (u32)!b << (bp + 1)) | 1u << bp, *f |= F_FINE;
            }
        }
}
static void pass_rest(struct t1 *t, int bp) {
    const u8 *zc = ZC[t->kind];
    int st = t->st;
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++) {
            u16 *f = &t->fl[(y0 + 1) * st + x + 1];
            int y = y0;
            if (y0 + 3 < t->h &&
                !((f[0] | f[st] | f[2 * st] | (t->causal ? f[3 * st] & ~F_BELOW : f[3 * st])) &
                    (F_SIG | F_SEEN | F_NEAR))) {
                if (!mq_bit(&t->q, &t->cx[17])) continue;
                int r = mq_bit(&t->q, &t->cx[18]) << 1;
                r |= mq_bit(&t->q, &t->cx[18]);
                y += r, f += r * st;
                born(t, f, &t->v[y * t->w + x], t->causal && r == 3 ? *f & ~F_BELOW : *f, bp, false);
                y++, f += st;
            }
            for (; y < MIN(y0 + 4, t->h); y++, f += st) {
                int fl = t->causal && y == y0 + 3 ? *f & ~F_BELOW : *f;
                if (!(fl & (F_SIG | F_SEEN)) && mq_bit(&t->q, &t->cx[zc[fl & F_NEAR]]))
                    born(t, f, &t->v[y * t->w + x], fl, bp, false);
                *f &= ~F_SEEN;
            }
        }
}

static void contexts(struct t1 *t) {
    memset(t->cx, 0, sizeof(t->cx)), t->cx[0] = 4 << 1, t->cx[17] = 3 << 1, t->cx[18] = 46 << 1;
}

static bool block(struct jpx *j, const struct band *b, const struct cblk *c, int w, int h) {
    struct t1 *t = j->t1;
    int style = b->q->style, planes = b->bits + b->q->roi - c->zeros, bp = planes - 1, kind = 2, done = 0;
    if (planes < 1 || planes > 30) return false;
    t->w = w, t->h = h, t->st = w + 2, t->kind = b->kind, t->causal = style & 8;
    memset(t->fl, 0, (size_t)(w + 2) * (h + 2) * sizeof(u16)), memset(t->v, 0, (size_t)w * h * 4);
    contexts(t);
    for (const struct piece *p = c->first; p && bp >= 0;) {
        // everything up to the end of this piece of arithmetic code
        const struct piece *e = p;
        size_t n = p->n;
        int passes = p->passes;
        while (!e->last && e->next) e = e->next, n += e->n, passes += e->passes;
        const u8 *data = p->p;
        if (e != p) {
            if (n > j->ntmp) {
                u8 *more = realloc(j->tmp, n * 2);
                if (!more) return false;
                j->tmp = more, j->ntmp = n * 2;
            }
            size_t at = 0;
            for (const struct piece *k = p;; k = k->next) {
                memcpy(j->tmp + at, k->p, k->n), at += k->n;
                if (k == e) break;
            }
            data = j->tmp;
        }
        bool raw = style & 1 && done >= 10 && kind < 2;
        if (raw) t->raw = (struct hb){ data, data + n };
        else mq_open(&t->q, data, data + n);
        for (; passes-- && bp >= 0; done++) {
            if (kind == 0) pass_near(t, bp, raw);
            else if (kind == 1) pass_fine(t, bp, raw);
            else {
                pass_rest(t, bp);
                if (style & 32)
                    for (int k = 0; k < 4; k++) mq_bit(&t->q, &t->cx[18]);
            }
            if (style & 2) contexts(t);
            if (++kind == 3) kind = 0, bp--;
        }
        p = e->next;
    }
    return true;
}

static void band_fill(struct jpx *j, struct band *b, int row) {
    int y0 = MAX(b->y0, (b->gy + row) << b->ch), y1 = MIN(b->y1, (b->gy + row + 1) << b->ch), bw = b->x1 - b->x0,
        roi = b->q->roi;
    if (!b->buf) b->buf = mem_get(&j->m, (size_t)bw * MIN(1 << b->ch, b->y1 - b->y0) * (b->wide ? 4 : 2));
    b->row = row, b->top = y0;
    memset(b->buf, 0, (size_t)bw * (y1 - y0) * (b->wide ? 4 : 2));
    for (int i = 0; i < b->nx; i++) {
        const struct cblk *c = &b->cb[row * b->nx + i];
        int x0 = MAX(b->x0, (b->gx + i) << b->cw), x1 = MIN(b->x1, (b->gx + i + 1) << b->cw), w = x1 - x0;
        if (!c->first || j->d->stop || !block(j, b, c, w, y1 - y0)) continue;
        const u32 *v = j->t1->v;
        for (int y = 0; y < y1 - y0; y++, v += w) {
            i32 *o4 = (i32 *)b->buf + (size_t)y * bw + x0 - b->x0;
            i16 *o2 = (i16 *)b->buf + (size_t)y * bw + x0 - b->x0;
            for (int x = 0; x < w; x++) {
                i32 m = v[x] & 0x7FFFFFFF;
                if (roi && m >> 1 >> roi) m >>= roi;
                if (v[x] >> 31) m = -m;
                if (b->wide) o4[x] = m;
                else o2[x] = CLAMP(m, -32767, 32767);
            }
        }
    }
}

static void band_row(struct jpx *j, struct band *b, int y, void *out, bool rev) {
    int row = (y >> b->ch) - b->gy, w = b->x1 - b->x0;
    if (w <= 0) return;
    if (row != b->row) band_fill(j, b, row);
    const i32 *v4 = (i32 *)b->buf + (size_t)(y - b->top) * w;
    const i16 *v2 = (i16 *)b->buf + (size_t)(y - b->top) * w;
    if (rev) {
        i32 *o = out;
        if (b->wide)
            for (int x = 0; x < w; x++) o[x] = v4[x] / 2;
        else
            for (int x = 0; x < w; x++) o[x] = v2[x] / 2;
    } else {
        float *o = out, k = b->step * .5f;
        if (b->wide)
            for (int x = 0; x < w; x++) o[x] = v4[x] * k;
        else
            for (int x = 0; x < w; x++) o[x] = v2[x] * k;
    }
}

// ---- the wavelet
// ----------------------------------------------------------------------------------------------------------------
// every second row and column tells the difference to what the others make of it; the steps are taken back one by one.
// Beyond the borders the picture goes on as in a mirror.
static const float LIFT[4] = { .443506852043971f, .882911075530934f, -.052980118572961f, -1.586134342059924f };
#define SCALE 1.230174104914001f

static void lift_f(float *r, int w, int k, float c) {
    if (!k) r[0] -= 2 * c * r[1], k = 2;
    for (; k + 1 < w; k += 2) r[k] -= c * (r[k - 1] + r[k + 1]);
    if (k < w) r[k] -= 2 * c * r[k - 1];
}
static void lift_i(i32 *r, int w, int k, bool second) {
    if (second) {
        if (!k) r[0] += r[1], k = 2;
        for (; k + 1 < w; k += 2) r[k] += (r[k - 1] + r[k + 1]) >> 1;
        if (k < w) r[k] += r[k - 1];
    } else {
        if (!k) r[0] -= (2 * r[1] + 2) >> 2, k = 2;
        for (; k + 1 < w; k += 2) r[k] -= (r[k - 1] + r[k + 1] + 2) >> 2;
        if (k < w) r[k] -= (2 * r[k - 1] + 2) >> 2;
    }
}

static void *level_row(struct jpx *j, struct level *l);

static void level_load(struct jpx *j, struct level *l, int n, void *row) {  // the row n, put together from side to side
    int w = l->x1 - l->x0, a = l->x0 & 1, nl = (w + 1 - a) / 2, nh = w - nl;
    const void *lo = l->lo;
    if (w <= 0) return;
    if (n & 1) band_row(j, &l->b[1], n >> 1, l->lo, l->rev), band_row(j, &l->b[2], n >> 1, l->hi, l->rev);
    else lo = level_row(j, l->down), band_row(j, &l->b[0], n >> 1, l->hi, l->rev);
    if (l->rev) {
        i32 *r = row;
        const i32 *p = lo, *q = l->hi;
        for (int i = 0; i < nl; i++) r[2 * i + a] = p[i];
        for (int i = 0; i < nh; i++) r[2 * i + 1 - a] = q[i];
        if (w == 1) r[0] = a ? r[0] / 2 : r[0];
        else lift_i(r, w, a, false), lift_i(r, w, 1 - a, true);
    } else {
        float *r = row, k = n & 1 ? 1 / SCALE : SCALE, kl = k * SCALE, kh = k / SCALE;
        if (w == 1) kl = k, kh = k / 2;
        if (l->y1 - l->y0 == 1) kl /= k, kh /= k;
        const float *p = lo, *q = l->hi;
        for (int i = 0; i < nl; i++) r[2 * i + a] = p[i] * kl;
        for (int i = 0; i < nh; i++) r[2 * i + 1 - a] = q[i] * kh;
        if (w > 1)
            for (int s = 0; s < 4; s++) lift_f(r, w, s & 1 ? 1 - a : a, LIFT[s]);
    }
}

static void *level_row(struct jpx *j, struct level *l) {  // the next one; valid until the next call
    int v = l->out++, w = l->x1 - l->x0, steps = l->rev ? 2 : 4;
    if (v >= l->y1) v = l->y1 - 1, l->out = l->y1;
    if (!l->down) return band_row(j, l->b, v, l->ring, l->rev), l->ring;
#define ROW(n) ((char *)l->ring + (size_t)((n) % (steps + 2)) * w * 4)
    if (l->y1 - l->y0 == 1) {
        level_load(j, l, v, ROW(v));
        for (int x = 0; x < w && v & 1; x++)
            if (l->rev) ((i32 *)ROW(v))[x] /= 2;
            else ((float *)ROW(v))[x] /= 2;
        return ROW(v);
    }
    for (; l->next <= v + steps; l->next++) {
        int n = l->next;
        if (n < l->y1) level_load(j, l, n, ROW(n));
        for (int s = 0; s < steps; s++) {  // each step follows one row behind the last
            int k = n - 1 - s;
            if (k < l->y0 || k >= l->y1 || (k ^ s) & 1) continue;
            const void *a = ROW(k > l->y0 ? k - 1 : k + 1), *b = ROW(k + 1 < l->y1 ? k + 1 : k - 1);
            if (l->rev) {
                i32 *r = (i32 *)ROW(k);
                const i32 *p = a, *q = b;
                if (s)
                    for (int x = 0; x < w; x++) r[x] += (p[x] + q[x]) >> 1;
                else
                    for (int x = 0; x < w; x++) r[x] -= (p[x] + q[x] + 2) >> 2;
            } else {
                float *r = (float *)ROW(k), c = LIFT[s];
                const float *p = a, *q = b;
                for (int x = 0; x < w; x++) r[x] -= c * (p[x] + q[x]);
            }
        }
    }
    return ROW(v);
#undef ROW
}

// ---- how a tile is built
// ----------------------------------------------------------------------------------------------------------
static void *zeros(struct mem *m, size_t n) { return memset(mem_get(m, n), 0, n); }

static int tree_size(i64 w, i64 h) {
    int n = 0;
    for (; w * h > 1; w = (w + 1) / 2, h = (h + 1) / 2) n += w * h;
    return n + 1;
}
static struct node *tree_new(struct mem *m, int w, int h) {
    int n = tree_size(w, h);
    struct node *t = mem_get(m, n * sizeof(*t));
    for (int i = 0; i < n; i++) t[i] = (struct node){ 0, 0xFFFF };
    return t;
}
static bool tree(
    struct hb *b, struct node *t, int w, int h, int x, int y, int limit) {  // is the number less than limit?
    int at[32], n = 0, base = 0, low = 0;
    for (;; x >>= 1, y >>= 1, w = (w + 1) / 2, h = (h + 1) / 2) {
        at[n++] = base + y * w + x;
        if (w * h <= 1) break;
        base += w * h;
    }
    while (n--) {
        struct node *q = &t[at[n]];
        if (low > q->low) q->low = low;
        else low = q->low;
        while (low < limit && low < q->val)
            if (hbit(b, 0)) q->val = low;
            else low++;
        q->low = low;
    }
    return t[at[0]].val < limit;
}

static bool comp_build(struct jpx *j, struct tile *t, int k, i64 tx0, i64 ty0, i64 tx1, i64 ty1, size_t *all) {
    struct tcomp *c = &t->c[k];
    const struct coding *q = &t->pm.c[k];
    int L = q->levels, dx = j->c[k].dx, dy = j->c[k].dy;
    i64 cx0 = up_div(tx0, dx), cy0 = up_div(ty0, dy), cx1 = up_div(tx1, dx), cy1 = up_div(ty1, dy);
    if (L < j->small) return false;
    c->res = zeros(&j->m, (L + 1) * sizeof(*c->res));
    for (int r = 0; r <= L; r++) {
        struct res *R = &c->res[r];
        int s = L - r, px = q->pp[r] & 15, py = q->pp[r] >> 4, d = r > 0;
        R->x0 = up_shift(cx0, s), R->y0 = up_shift(cy0, s), R->x1 = up_shift(cx1, s), R->y1 = up_shift(cy1, s);
        if (d && (!px || !py)) return false;
        i64 pw = R->x1 > R->x0 ? up_shift(R->x1, px) - (R->x0 >> px) : 0,
            ph = R->y1 > R->y0 ? up_shift(R->y1, py) - (R->y0 >> py) : 0;
        if (!pw || !ph) pw = ph = 0;
        R->nb = d ? 3 : 1;
        for (int i = 0; i < R->nb; i++) {
            struct band *b = &R->b[i];
            int kind = d ? i + 1 : 0, at = d ? 3 * (r - 1) + kind : 0, hx = kind & 1, hy = kind >> 1;
            b->kind = kind, b->q = q, b->row = -1;
            b->x0 = d ? (R->x0 + 1 - hx) >> 1 : R->x0, b->x1 = d ? (R->x1 + 1 - hx) >> 1 : R->x1;
            b->y0 = d ? (R->y0 + 1 - hy) >> 1 : R->y0, b->y1 = d ? (R->y1 + 1 - hy) >> 1 : R->y1;
            b->cw = MIN(q->cw, px - d), b->ch = MIN(q->ch, py - d);
            if (at >= K_BANDS) return false;
            b->bits = q->guard + q->eps[at] - 1, b->wide = b->bits > 14 || q->roi;
            b->step = q->rev ? 1 : ldexpf(1 + q->mant[at] / 2048.f, j->c[k].prec + hx + hy - q->eps[at]);
            if (b->x1 > b->x0 && b->y1 > b->y0) {
                b->gx = b->x0 >> b->cw, b->gy = b->y0 >> b->ch;
                b->nx = up_shift(b->x1, b->cw) - b->gx, b->ny = up_shift(b->y1, b->ch) - b->gy;
                if ((*all += (size_t)b->nx * b->ny) > 1 << 21) return false;
                b->cb = zeros(&j->m, (size_t)b->nx * b->ny * sizeof(*b->cb));
            }
        }
        if ((*all += pw * ph) > 1 << 21) return false;
        struct prec **more = realloc(t->pr, (t->npr + pw * ph + 1) * sizeof(*more));
        if (!more) abort();
        t->pr = more;
        for (i64 y = 0; y < ph; y++)
            for (i64 x = 0; x < pw; x++) {
                struct prec *p = zeros(&j->pm_, sizeof(*p));
                t->pr[t->npr++] = p;
                i64 gx = (R->x0 >> px) + x, gy = (R->y0 >> py) + y;
                p->comp = k, p->res = r, p->k = y * pw + x;
                p->x = MIN(MAX(tx0, (gx << (px + s)) * dx), INT_MAX),
                p->y = MIN(MAX(ty0, (gy << (py + s)) * dy), INT_MAX);
                for (int i = 0; i < R->nb; i++) {
                    struct band *b = &R->b[i];
                    if (!b->cb) continue;
                    i64 x0 = MAX(b->x0, gx << (px - d)), x1 = MIN(b->x1, (gx + 1) << (px - d));
                    i64 y0 = MAX(b->y0, gy << (py - d)), y1 = MIN(b->y1, (gy + 1) << (py - d));
                    if (x0 >= x1 || y0 >= y1) continue;
                    p->b[i].x = (x0 >> b->cw) - b->gx, p->b[i].w = up_shift(x1, b->cw) - (x0 >> b->cw);
                    p->b[i].y = (y0 >> b->ch) - b->gy, p->b[i].h = up_shift(y1, b->ch) - (y0 >> b->ch);
                }
            }
    }
    // the steps of the wavelet, as far as they are wanted
    struct level *down = NULL;
    for (int r = 0; r <= L - j->small; r++) {
        struct res *R = &c->res[r];
        struct level *l = zeros(&j->m, sizeof(*l));
        int w = R->x1 - R->x0;
        *l = (struct level){ .down = down,
            .x0 = R->x0,
            .x1 = R->x1,
            .y0 = R->y0,
            .y1 = R->y1,
            .next = R->y0,
            .out = R->y0,
            .rev = q->rev,
            .b = R->b };
        l->ring = mem_get(&j->m, (size_t)(w + 1) * 4 * (!r ? 1 : q->rev ? 4 : 6));
        if (r) l->lo = mem_get(&j->m, (w / 2 + 2) * 4), l->hi = mem_get(&j->m, (w / 2 + 2) * 4);
        down = l;
        c->x0 = R->x0, c->x1 = R->x1, c->y0 = R->y0, c->y1 = R->y1;
    }
    c->top = down;
    return true;
}

// ---- packets
// ------------------------------------------------------------------------------------------------------------------------
static int seg_max(
    int style, int was) {  // how many passes one piece of arithmetic code holds; was: the last one, 0 the first
    if (style & 4) return 1;
    if (style & 1) return !was ? 10 : was == 1 || was == 10 ? 2 : 1;
    return 200;
}

static bool packet(struct jpx *j, struct tile *t, struct prec *p) {
    while (t->at < t->npart && t->part[t->at].p >= t->part[t->at].e) t->at++;
    if (t->at >= t->npart || j->d->stop) return false;
    struct rd *in = &t->part[t->at];
    if (in->e - in->p >= 6 && in->p[0] == 0xFF && in->p[1] == 0x91) in->p += 6;
    struct rd *head = t->packed ? &t->head : in;
    struct hb b = { head->p, head->e };
    struct res *R = &t->c[p->comp].res[p->res];
    int style = t->pm.c[p->comp].style;
    bool keep = p->res <= t->pm.c[p->comp].levels - j->small;
    struct piece **chain = (struct piece **)j->tmp;
    int n = 0;
    if (hbit(&b, 0))
        for (int i = 0; i < R->nb; i++) {
            int w = p->b[i].w, h = p->b[i].h;
            if (w && !p->b[i].in) p->b[i].in = tree_new(&j->pm_, w, h), p->b[i].zero = tree_new(&j->pm_, w, h);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    struct cblk *c = &R->b[i].cb[(size_t)(p->b[i].y + y) * R->b[i].nx + p->b[i].x + x];
                    if (b.over) return false;
                    if (!(c->seen ? hbit(&b, 0) : tree(&b, p->b[i].in, w, h, x, y, p->layer + 1))) continue;
                    if (!c->seen) {
                        int z = 1;
                        while (z < 80 && !tree(&b, p->b[i].zero, w, h, x, y, z)) z++;
                        c->seen = true, c->zeros = z - 1, c->len = 3, c->segmax = seg_max(style, 0);
                    }
                    int passes = 1;
                    if (hbit(&b, 0)) {
                        passes = 2;
                        if (hbit(&b, 0)) {
                            int v = hbit(&b, 0) << 1;
                            v |= hbit(&b, 0), passes = 3 + v;
                            if (v == 3) {
                                v = 0;
                                for (int k = 0; k < 5; k++) v = v << 1 | hbit(&b, 0);
                                passes = 6 + v;
                                if (v == 31) {
                                    v = 0;
                                    for (int k = 0; k < 7; k++) v = v << 1 | hbit(&b, 0);
                                    passes = 37 + v;
                                }
                            }
                        }
                    }
                    while (hbit(&b, 0) && !b.over) c->len++;
                    while (passes) {
                        int k = MIN(passes, c->segmax - c->inseg), bits = c->len + 31 - __builtin_clz(k);
                        u32 len = 0;
                        if (bits > 31) return false;
                        for (int q = 0; q < bits; q++) len = len << 1 | hbit(&b, 0);
                        c->inseg += k, passes -= k;
                        struct piece *pc = keep ? mem_get(&j->m, sizeof(*pc)) : mem_get(&j->pm_, sizeof(*pc));
                        *pc = (struct piece){ NULL, NULL, len, k, c->inseg == c->segmax };
                        if (pc->last) c->segmax = seg_max(style, c->segmax), c->inseg = 0;
                        if (keep) {
                            if (c->end) c->end->next = pc;
                            else c->first = pc;
                            c->end = pc;
                        }
                        if ((size_t)(n + 1) * sizeof(pc) > j->ntmp) {
                            u8 *more = realloc(j->tmp, j->ntmp * 2 + 65536);
                            if (!more) abort();
                            j->tmp = more, j->ntmp = j->ntmp * 2 + 65536;
                        }
                        chain = (struct piece **)j->tmp, chain[n++] = pc;
                    }
                }
        }
    if (b.v == 0xFF && b.p < b.e) b.p++;
    if (b.e - b.p >= 2 && b.p[0] == 0xFF && b.p[1] == 0x92) b.p += 2;
    head->p = b.p;
    bool whole = !b.over;
    for (int i = 0; i < n; i++) {
        struct piece *pc = chain[i];
        size_t left = in->e - in->p;
        if (pc->n > left) pc->n = left, whole = false;
        pc->p = in->p, in->p += pc->n;
    }
    p->layer++;
    return whole;
}

static int by_key(const void *a, const void *b) {
    const struct prec *p = *(struct prec *const *)a, *q = *(struct prec *const *)b;
    for (int i = 0; i < 5; i++)
        if (p->key[i] != q->key[i]) return p->key[i] < q->key[i] ? -1 : 1;
    return 0;
}

static void packets(struct jpx *j, struct tile *t) {
    struct order whole = { 0, 33, 0, COMPS, t->pm.layers, t->pm.kind }, *o = t->pm.npoc ? t->pm.poc : &whole;
    for (int i = 0; i < MAX(t->pm.npoc, 1); i++, o++) {
        int kind = o->kind;
        for (int k = 0; k < t->npr; k++) {
            struct prec *p = t->pr[k];
            const int by[5][5] = { { p->res, p->comp, p->k }, { p->res, p->comp, p->k },
                { p->res, p->y, p->x, p->comp, p->k }, { p->y, p->x, p->comp, p->res, p->k },
                { p->comp, p->y, p->x, p->res, p->k } };
            memcpy(p->key, by[kind], sizeof(p->key));
        }
        qsort(t->pr, t->npr, sizeof(*t->pr), by_key);
#define IN(p) (p->res >= o->r0 && p->res < o->r1 && p->comp >= o->c0 && p->comp < o->c1)
        int layers = MIN(o->l1, t->pm.layers);
        if (kind == 0) {
            for (int l = 0; l < layers; l++)
                for (int k = 0; k < t->npr; k++)
                    if (IN(t->pr[k]) && t->pr[k]->layer == l && !packet(j, t, t->pr[k])) return;
        } else if (kind == 1) {
            for (int a = 0, e; a < t->npr; a = e) {
                for (e = a; e < t->npr && t->pr[e]->res == t->pr[a]->res; e++) {}
                for (int l = 0; l < layers; l++)
                    for (int k = a; k < e; k++)
                        if (IN(t->pr[k]) && t->pr[k]->layer == l && !packet(j, t, t->pr[k])) return;
            }
        } else
            for (int k = 0; k < t->npr; k++)
                while (IN(t->pr[k]) && t->pr[k]->layer < layers)
                    if (!packet(j, t, t->pr[k])) return;
#undef IN
    }
}

// ---- the head of the file and of tiles
// ------------------------------------------------------------------------------------------------
static bool coding(struct rd *r, struct coding *c, bool sizes) {
    c->levels = be(r, 1), c->cw = be(r, 1) + 2, c->ch = be(r, 1) + 2, c->style = be(r, 1), c->rev = be(r, 1) == 1;
    if (c->levels > 32 || c->cw > 10 || c->ch > 10 || c->cw + c->ch > 12 || c->style & 0xC0) return false;
    for (int i = 0; i <= c->levels; i++) c->pp[i] = sizes ? be(r, 1) : 0xFF;
    return true;
}
static void quantity(struct rd *r, struct coding *c) {
    int v = be(r, 1);
    c->qstyle = v & 31, c->guard = v >> 5;
    if (c->qstyle == 1) {
        v = be(r, 2);
        for (int i = 0; i < K_BANDS; i++) c->eps[i] = MAX((v >> 11) - (i ? (i - 1) / 3 : 0), 0), c->mant[i] = v & 2047;
    } else
        for (int i = 0; i < K_BANDS; i++) {
            v = r->p < r->e ? be(r, c->qstyle ? 2 : 1) : 0;
            c->eps[i] = c->qstyle ? v >> 11 : v >> 3, c->mant[i] = c->qstyle ? v & 2047 : 0;
        }
}

static bool marker(struct jpx *j, struct param *q, int m, struct rd r) {  // one that says how the picture is coded
    int wide = j->nc < 257 ? 1 : 2;
    if (m == 0xFF52) {  // COD
        int s = be(&r, 1);
        struct coding c = { 0 };
        q->kind = MIN(be(&r, 1), 4), q->layers = MAX(be(&r, 2), 1), q->mct = be(&r, 1);
        if (!coding(&r, &c, s & 1)) return false;
        for (int i = 0; i < j->nc; i++)
            if (!q->c[i].own) {
                struct coding *o = &q->c[i];
                o->levels = c.levels, o->cw = c.cw, o->ch = c.ch, o->style = c.style, o->rev = c.rev,
                memcpy(o->pp, c.pp, sizeof(c.pp));
            }
    } else if (m == 0xFF53) {  // COC
        u32 i = be(&r, wide), s = be(&r, 1);
        if (i < (u32)j->nc) return q->c[i].own = true, coding(&r, &q->c[i], s & 1);
    } else if (m == 0xFF5C) {  // QCD
        struct coding c;
        quantity(&r, &c);
        for (int i = 0; i < j->nc; i++)
            if (!q->c[i].qown) {
                struct coding *o = &q->c[i];
                o->qstyle = c.qstyle, o->guard = c.guard, memcpy(o->eps, c.eps, sizeof(c.eps)),
                memcpy(o->mant, c.mant, sizeof(c.mant));
            }
    } else if (m == 0xFF5D) {  // QCC
        u32 i = be(&r, wide);
        if (i < (u32)j->nc) q->c[i].qown = true, quantity(&r, &q->c[i]);
    } else if (m == 0xFF5E) {  // RGN
        u32 i = be(&r, wide), s = be(&r, 1), v = be(&r, 1);
        if (i < (u32)j->nc && !s) q->c[i].roi = MIN(v, 31);
    } else if (m == 0xFF5F) {  // POC
        int n = (r.e - r.p) / (5 + 2 * wide);
        struct order *o = mem_get(&j->keep, (q->npoc + n + 1) * sizeof(*o));
        memcpy(o, q->poc ? q->poc : o, q->npoc * sizeof(*o));
        for (int i = 0; i < n; i++) {
            struct order *k = &o[q->npoc + i];
            k->r0 = be(&r, 1), k->c0 = be(&r, wide), k->l1 = be(&r, 2), k->r1 = be(&r, 1), k->c1 = be(&r, wide),
            k->kind = MIN(be(&r, 1), 4);
            if (!k->c1) k->c1 = 256;
        }
        q->poc = o, q->npoc += n;
    }
    return true;
}

static bool tile_open(struct jpx *j, struct tile *t, int num) {
    int n = 0;
    bool fresh = true;
    size_t all = 0;
    memcpy(&t->pm, &j->pm, sizeof(t->pm));
    for (int i = 0; i < j->nc; i++) t->pm.c[i].own = t->pm.c[i].qown = false;
    for (int i = 0; i < j->npart; i++) n += j->part[i].tile == (u32)num;
    t->part = mem_get(&j->m, (n + 1) * sizeof(*t->part));
    struct coding kept[COMPS];
    memcpy(kept, j->pm.c, sizeof(kept));
    u8 *heads = NULL;
    size_t nheads = 0;
    for (int i = 0; i < j->npart; i++) {
        struct rd r = { j->part[i].p, j->part[i].e };
        if (j->part[i].tile != (u32)num) continue;
        while (r.e - r.p >= 2) {
            int m = be(&r, 2);
            if (m == 0xFF93) break;
            int len = be(&r, 2);
            if (len < 2 || len - 2 > r.e - r.p) return false;
            struct rd in = { r.p, r.p + len - 2 };
            r.p = in.e;
            if (m == 0xFF5F && fresh) t->pm.npoc = 0, t->pm.poc = NULL, fresh = false;
            if (m == 0xFF61 && len > 3) {  // PPT: heads of packets
                u8 *more = realloc(heads, nheads + len - 3);
                if (!more) abort();
                memcpy(more + nheads, in.p + 1, len - 3), heads = more, nheads += len - 3;
            } else if (!marker(j, &t->pm, m, in)) return free(heads), false;
        }
        if (j->ppm && j->ppm[i].p) {
            size_t k = j->ppm[i].e - j->ppm[i].p;
            u8 *more = realloc(heads, nheads + k + 1);
            if (!more) abort();
            memcpy(more + nheads, j->ppm[i].p, k), heads = more, nheads += k;
        }
        t->part[t->npart++] = r;
    }
    if (heads) {
        u8 *p = mem_get(&j->m, nheads);
        memcpy(p, heads, nheads), free(heads);
        t->packed = true, t->head = (struct rd){ p, p + nheads };
    }
    int p = num % j->ntx, q = num / j->ntx;
    i64 x0 = MAX(j->TX + p * j->TW, j->X0), x1 = MIN(j->TX + (p + 1) * j->TW, j->X1);
    i64 y0 = MAX(j->TY + q * j->TH, j->Y0), y1 = MIN(j->TY + (q + 1) * j->TH, j->Y1);
    bool ok = true;
    for (int k = 0; k < j->nc && ok; k++) ok = comp_build(j, t, k, x0, y0, x1, y1, &all);
    if (ok && t->npart) packets(j, t);
    free(t->pr), t->pr = NULL;
    t->mct = t->pm.mct && j->group && t->pm.c[0].rev == t->pm.c[1].rev && t->pm.c[0].rev == t->pm.c[2].rev;
    return ok;
}

static void tiles_open(struct jpx *j) {  // the next row of tiles
    mem_free(&j->m);
    j->tile = zeros(&j->m, j->ntx * sizeof(*j->tile));
    j->ty++;
    for (int i = 0; i < j->ntx; i++) {
        struct tile *t = &j->tile[i];
        t->ok = tile_open(j, t, j->ty * j->ntx + i);
        mem_free(&j->pm_);
    }
}

// ---- rows
// ------------------------------------------------------------------------------------------------------------------------------
static void to_bytes(struct jpx *j, int k, const void *in, bool rev, int n, u8 *out) {
    int prec = j->c[k].prec;
    float most = ldexpf(1, prec) - 1, add = ldexpf(1, prec - 1), f = j->c[k].used && j->what == 2 ? 1 : 255 / most;
    if (rev && prec == 8) {
        const i32 *v = in;
        for (int x = 0; x < n; x++) out[x] = CLAMP(v[x] + 128, 0, 255);
    } else if (rev) {
        const i32 *v = in;
        for (int x = 0; x < n; x++) out[x] = MIN(clampf(v[x] + add, 0, most) * f + .5f, 255);
    } else {
        const float *v = in;
        for (int x = 0; x < n; x++) {
            float a = v[x] + add;
            a = a < 0 ? 0 : a > most ? most : a, a = a * f + .5f;
            out[x] = a > 255 ? 255 : (int)a;
        }
    }
}

static bool advance(struct jpx *j, int k) {  // the next row of a colour; the first three together
    int a = j->group && k < 3 ? 0 : k, e = j->group && k < 3 ? 3 : k + 1, v = j->c[k].next;
    if (v >= j->c[k].y0 + j->c[k].h) return false;
    for (;;) {
        // rows of tiles have the same height in all of them
        int bottom = 0;
        for (int i = 0; j->tile && i < j->ntx; i++)
            if (j->tile[i].ok) bottom = MAX(bottom, j->tile[i].c[k].y1);
        if (!bottom && j->tile)
            bottom = up_shift(up_div(MIN(j->TY + (j->ty + 1ll) * j->TH, j->Y1), j->c[k].dy), j->small);
        if (v < bottom) break;
        if (j->ty + 1 >= j->nty || j->d->stop) return false;
        tiles_open(j);
    }
    for (int i = 0; i < j->ntx; i++) {
        struct tile *t = &j->tile[i];
        if (!t->ok) continue;
        int w = t->c[a].x1 - t->c[a].x0;
        void *r[3] = { 0 };
        if (w <= 0) continue;
        for (int c = a; c < e; c++) r[c - a] = level_row(j, t->c[c].top);
        if (t->mct &&
            e - a == 3) {  // light and two differences: into other rows, as the wavelet needs its own once more
            if (!t->mix) t->mix = mem_get(&j->m, (size_t)w * 12);
            const i32 *p = r[0], *q = r[1], *o = r[2];
            i32 *R = t->mix, *G = R + w, *B = G + w;
            if (t->pm.c[0].rev)
                for (int x = 0; x < w; x++) G[x] = p[x] - ((q[x] + o[x]) >> 2), R[x] = o[x] + G[x], B[x] = q[x] + G[x];
            else {
                const float *y = r[0], *cb = r[1], *cr = r[2];
                float *fr = t->mix, *fg = fr + w, *fb = fg + w;
                for (int x = 0; x < w; x++)
                    fr[x] = y[x] + 1.402f * cr[x], fg[x] = y[x] - .344136f * cb[x] - .714136f * cr[x],
                    fb[x] = y[x] + 1.772f * cb[x];
            }
            r[0] = R, r[1] = G, r[2] = B;
        }
        for (int c = a; c < e; c++) to_bytes(j, c, r[c - a], t->pm.c[c].rev, w, j->c[c].line + t->c[c].x0 - j->c[c].x0);
    }
    for (int c = a; c < e; c++) j->c[c].next++;
    return true;
}

static bool jpx_row(struct source *s, u8 *out) {
    struct jpx *j = (void *)s;
    if (j->y >= s->h) return false;
    for (int i = 0; i < j->nch; i++) {
        int k = j->ch[i].comp, want = j->c[k].y0 + (i64)j->y * j->c[k].h / s->h;
        if (!j->c[k].used) continue;
        while (j->c[k].next <= want)
            if (!advance(j, k)) return false;
    }
    j->y++;
    int n = s->n, w = s->w;
    for (int i = 0; i < n + (j->alpha != NULL); i++) {
        int c = j->chan[i], k = j->ch[c].comp, col = j->ch[c].col, step = i < n ? n : 1, cw = j->c[k].w;
        const u8 *l = j->c[k].line, *pal = col >= 0 ? j->pal + col : NULL;
        u8 *o = i < n ? out + i : j->alpha;
        if (cw == w && !pal)
            for (int x = 0; x < w; x++, o += step) *o = l[x];
        else
            for (int x = 0; x < w; x++, o += step) {
                int v = l[cw == w ? x : (i64)x * cw / w];
                *o = pal ? pal[MIN(v, j->npal - 1) * j->ncol] : v;
            }
    }
    if (j->space == 18 && n == 3 && !j->what)  // sYCC
        for (int x = 0; x < w; x++, out += 3) {
            float y = out[0], b = out[1] - 128, r = out[2] - 128;
            out[0] = clampf(y + 1.402f * r, 0, 255) + .5f,
            out[1] = clampf(y - .344136f * b - .714136f * r, 0, 255) + .5f,
            out[2] = clampf(y + 1.772f * b, 0, 255) + .5f;
        }
    return true;
}

static void jpx_close(struct source *s) {
    struct jpx *j = (void *)s;
    mem_free(&j->m), mem_free(&j->pm_), mem_free(&j->keep);
    for (int i = 0; i < COMPS; i++) free(j->c[i].line);
    free(j->part), free(j->ppm), free(j->tmp), free(j->t1), free(j->pal), free(j->alpha);
}

// ---- the file
// --------------------------------------------------------------------------------------------------------------------------
static void boxes(struct jpx *j, struct rd r, struct rd *code, int deep) {
    while (r.e - r.p >= 8 && !code->p) {
        u64 len = be(&r, 4);
        u32 kind = be(&r, 4);
        size_t head = 8;
        if (len == 1) len = (u64)be(&r, 4) << 32, len |= be(&r, 4), head = 16;
        if (!len || len - head > (size_t)(r.e - r.p) || len < head) len = r.e - r.p + head;
        struct rd b = { r.p, r.p + (len - head) };
        r.p = b.e;
        if (kind == 0x6A703263) *code = b;                           // jp2c
        else if (kind == 0x6A703268 && !deep) boxes(j, b, code, 1);  // jp2h
        else if (kind == 0x636F6C72 && !j->space) {                  // colr
            int how = be(&b, 1);
            be(&b, 2);
            j->space = how == 1 ? be(&b, 4) : 1;
        } else if (kind == 0x70636C72 && !j->pal) {  // pclr
            int n = be(&b, 2), c = be(&b, 1), bits[256];
            if (!n || !c || n > 1024) continue;
            for (int i = 0; i < c; i++) bits[i] = (be(&b, 1) & 127) + 1;
            j->pal = calloc(n, c);
            if (!j->pal) abort();
            j->npal = n, j->ncol = c;
            for (int i = 0; i < n * c; i++) {
                int d = bits[i % c];
                u32 v = be(&b, (d + 7) / 8);
                j->pal[i] = d == 8 ? v : v * 255. / (ldexp(1, d) - 1) + .5;
            }
        } else if (kind == 0x636D6170) {  // cmap
            for (j->nch = 0; b.e - b.p >= 4 && j->nch < COMPS; j->nch++) {
                int c = be(&b, 2), how = be(&b, 1), col = be(&b, 1);
                j->ch[j->nch].comp = MIN(c, 255), j->ch[j->nch].col = how == 1 ? col : -1;
            }
        } else if (kind == 0x63646566) {  // cdef
            for (int n = be(&b, 2); n-- && b.e - b.p >= 6;) {
                u32 c = be(&b, 2), t = be(&b, 2), a = be(&b, 2);
                if (c < COMPS) j->ch[c].kind = t ? 1 : 0, j->ch[c].to = a;
            }
        }
    }
}

static bool scan(struct jpx *j, struct rd r, int small) {  // the head of the picture, and where its tiles are
    int least = 32, cap = 0;
    u8 *ppm = NULL;
    size_t nppm = 0;
    bool sized = false;
    if (be(&r, 2) != 0xFF4F) return false;
    while (r.e - r.p >= 4) {
        const u8 *at = r.p;
        int m = be(&r, 2);
        if (m == 0xFFD9) break;
        int len = be(&r, 2);
        if (len < 2 || len - 2 > r.e - r.p) break;
        struct rd in = { r.p, r.p + len - 2 };
        r.p = in.e;
        if (m == 0xFF51 && !sized) {  // SIZ
            be(&in, 2);
            j->X1 = be(&in, 4), j->Y1 = be(&in, 4), j->X0 = be(&in, 4), j->Y0 = be(&in, 4);
            j->TW = be(&in, 4), j->TH = be(&in, 4), j->TX = be(&in, 4), j->TY = be(&in, 4), j->nc = be(&in, 2);
            if (j->nc < 1 || j->nc > COMPS || j->X1 <= j->X0 || j->Y1 <= j->Y0 || !j->TW || !j->TH || j->X1 > INT_MAX ||
                j->Y1 > INT_MAX)
                return false;
            if (j->TX > j->X0 || j->TY > j->Y0 || j->TX + j->TW <= j->X0 || j->TY + j->TH <= j->Y0 ||
                j->X1 - j->X0 > 1 << 20 || j->Y1 - j->Y0 > 1 << 20)
                return false;
            i64 nx = up_div(j->X1 - j->TX, j->TW), ny = up_div(j->Y1 - j->TY, j->TH);
            if (nx * ny > 65535) return false;
            j->ntx = nx, j->nty = ny;
            for (int i = 0; i < j->nc; i++) {
                int v = be(&in, 1);
                j->c[i].prec = (v & 127) + 1, j->c[i].sign = v >> 7, j->c[i].dx = be(&in, 1), j->c[i].dy = be(&in, 1);
                if (j->c[i].prec > 24 || !j->c[i].dx || !j->c[i].dy) return false;
            }
            sized = true;
        } else if (!sized) return false;
        else if (m == 0xFF60 && len > 3) {  // PPM
            u8 *more = realloc(ppm, nppm + len - 3);
            if (!more) abort();
            memcpy(more + nppm, in.p + 1, len - 3), ppm = more, nppm += len - 3;
        } else if (m == 0xFF90) {  // SOT
            u32 tile = be(&in, 2), size = be(&in, 4);
            if (j->npart == cap && !(j->part = realloc(j->part, (cap = cap * 2 + 16) * sizeof(*j->part)))) abort();
            const u8 *e = size && size <= (size_t)(r.e - at) && size >= 14 ? at + size : r.e;
            j->part[j->npart++] = (struct part){ tile, r.p, e };
            for (struct rd h = { r.p, e }; h.e - h.p >= 4;) {  // fewer steps in this tile?
                int k = be(&h, 2);
                if (k == 0xFF93) break;
                int n = be(&h, 2);
                if (k == 0xFF52 && h.e - h.p > 5) least = MIN(least, h.p[5]);
                if (k == 0xFF53 && h.e - h.p > 2) least = MIN(least, h.p[2]);
                h.p += MIN(MAX(n - 2, 0), h.e - h.p);
            }
            r.p = e;
        } else if (!marker(j, &j->pm, m, in)) return free(ppm), false;
    }
    if (!sized || !j->npart || !j->pm.layers) return free(ppm), false;
    for (int i = 0; i < j->nc; i++) least = MIN(least, j->pm.c[i].levels);
    while (j->small < least && 2 << j->small <= small) j->small++;
    if (ppm) {
        u8 *p = mem_get(&j->keep, nppm);
        memcpy(p, ppm, nppm), free(ppm);
        j->ppm = calloc(j->npart, sizeof(*j->ppm));
        if (!j->ppm) abort();
        struct rd q = { p, p + nppm };
        for (int i = 0; i < j->npart && q.e - q.p >= 4; i++) {
            u32 n = be(&q, 4);
            j->ppm[i].p = q.p, q.p += MIN(n, (size_t)(q.e - q.p)), j->ppm[i].e = q.p;
        }
    }
    return true;
}

struct source *jpx_open(struct pdfin *d, const u8 *b, size_t n, int small, int what, const u8 **alpha) {
    struct jpx *j = calloc(1, sizeof(*j));
    struct rd all = { b, b + n }, code = { 0 };
    if (!j) abort();
    tables();
    j->d = d, j->what = what, j->ty = -1, j->s.row = jpx_row, j->s.close = jpx_close;
    for (int i = 0; i < COMPS; i++) j->ch[i].comp = i, j->ch[i].col = -1, j->ch[i].to = i + 1;
    if (n > 12 && !(b[0] == 0xFF && b[1] == 0x4F)) boxes(j, all, &code, 0);
    if (!code.p) {
        size_t i = 0;
        while (i + 4 < n && !(b[i] == 0xFF && b[i + 1] == 0x4F && b[i + 2] == 0xFF && b[i + 3] == 0x51)) i++;
        code = (struct rd){ b + i, b + n };
    }
    if (!scan(j, code, small)) goto bad;
    if (!j->pal || !j->nch || what == 2) {  // no colour table: the numbers are the colours
        for (int i = 0; i < COMPS; i++) j->ch[i].comp = i, j->ch[i].col = -1;
        j->nch = what == 2 ? 1 : j->nc;
    }
    int op = -1;
    for (int i = 0; i < j->nch; i++) {
        if (j->ch[i].comp >= j->nc || j->ch[i].col >= j->ncol) goto bad;
        if (j->ch[i].kind) op = i;
        else j->chan[j->colors++] = i;
    }
    if (!j->colors) j->chan[j->colors++] = 0, op = -1;
    for (int i = 0; i < j->colors; i++)  // in the order of the colours
        for (int k = i + 1; k < j->colors; k++)
            if (j->ch[j->chan[k]].to < j->ch[j->chan[i]].to) {
                int t = j->chan[i];
                j->chan[i] = j->chan[k], j->chan[k] = t;
            }
    if (op < 0 && j->colors == 2) op = j->chan[1], j->colors = 1;  // gray and something else
    j->group = j->nc >= 3 && j->c[0].dx == j->c[1].dx && j->c[0].dx == j->c[2].dx && j->c[0].dy == j->c[1].dy &&
        j->c[0].dy == j->c[2].dy;
    for (int i = 0; i < j->nc; i++) {
        i64 x0 = up_shift(up_div(j->X0, j->c[i].dx), j->small), x1 = up_shift(up_div(j->X1, j->c[i].dx), j->small);
        i64 y0 = up_shift(up_div(j->Y0, j->c[i].dy), j->small), y1 = up_shift(up_div(j->Y1, j->c[i].dy), j->small);
        if (x1 <= x0 || y1 <= y0) goto bad;
        j->c[i].x0 = x0, j->c[i].y0 = j->c[i].next = y0, j->c[i].w = x1 - x0, j->c[i].h = y1 - y0;
        if (!(j->c[i].line = calloc(1, x1 - x0 + 16))) abort();
    }
    for (int i = 0; i < j->nch; i++) j->c[j->ch[i].comp].used = true;
    j->s.w = j->c[0].w, j->s.h = j->c[0].h, j->s.n = j->colors;
    if (op >= 0 && alpha) {
        if (!(j->alpha = malloc(j->s.w + 16))) abort();
        j->chan[j->colors] = op, *alpha = j->alpha;
    }
    if (!(j->t1 = calloc(1, sizeof(*j->t1)))) abort();
    return &j->s;
bad:
    src_close(&j->s);
    return NULL;
}
