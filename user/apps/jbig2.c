// SPDX-License-Identifier: GPL-3.0-or-later
// Black and white pictures of scanners (JBIG2, ITU T.88), see pdfpaint.h. Letters that occur often are in the file
// once and are put on the page like type; they can be refined afterwards. Numbers come in arithmetic or Huffman codes.
#include "mq.h"
#include "pdfpaint.h"

enum { OOB = INT_MIN, MOST = 64 << 20 };  // "no number"; bytes of one bitmap
enum { C_OR, C_AND, C_XOR, C_XNOR, C_REPLACE };

struct bm {
    int w, h, n;  // n: bytes of a row
    u8 *b;        // 1 is black
};
struct hline {
    u8 len, more;  // bits of the code, bits behind it (33: 32 bits downwards, 34: no number)
    i32 from;
};
struct huff {
    int n, count[33], *order;
    struct hline *l;
};
struct bits {
    const u8 *p, *e;
    int k;  // bits of *p that are used
    bool over;
};
struct ints {  // contexts of the numbers in arithmetic code
    u8 dt[512], fs[512], ds[512], it[512], ri[512], rdw[512], rdh[512], rdx[512], rdy[512], *id;
};
struct seg {
    struct seg *next;
    u32 num;
    struct bm **sym;  // letters or patterns
    int nsym, type;
    struct huff *codes;
    struct bm *pic;
    u8 *gb, *gr;  // contexts for the next dictionary
};
struct jb {
    struct pdfin *d;
    struct mem m;
    struct seg *segs, **ref;
    int nref, table;  // table: the next own code that is used
    struct bm page;
    size_t room;
    bool grows, bad;
    u8 paper;
    struct huff *std[16];
};

static bool wrong(struct jb *j) { return j->bad = true, false; }

// ---- bits and bitmaps
// ----------------------------------------------------------------------------------------------------
static u32 get(struct bits *b, int n) {
    u32 v = 0;
    while (n > 0) {
        if (b->p >= b->e) return b->over = true, 0;
        int t = MIN(n, 8 - b->k);
        v = v << t | (*b->p >> (8 - b->k - t) & ((1 << t) - 1));
        if ((b->k += t) == 8) b->k = 0, b->p++;
        n -= t;
    }
    return v;
}
static void whole(struct bits *b) {
    if (b->k) b->k = 0, b->p++;
}
static void skip(struct bits *b, size_t n) { b->p += MIN(n, (size_t)(b->e - b->p)); }

static struct bm *bm_new(struct jb *j, i64 w, i64 h) {
    if (w < 0 || h < 0 || w > 1 << 24 || h > 1 << 24 || (w + 7) / 8 * h > MOST || j->m.all > 4u * MOST)
        return wrong(j), NULL;
    size_t n = (w + 7) / 8;
    struct bm *b = mem_get(&j->m, sizeof(*b) + n * h);
    *b = (struct bm){ w, h, n, (u8 *)(b + 1) };
    memset(b->b, 0, n * h);
    return b;
}

static void bm_put(struct bm *d, const struct bm *s, i64 x, i64 y, int op) {
    i64 x0 = MAX(x, 0), x1 = MIN(x + s->w, d->w), y0 = MAX(y, 0), y1 = MIN(y + s->h, d->h);
    if (x0 >= x1) return;
    int k0 = x0 >> 3, k1 = (x1 - 1) >> 3, m0 = 255 >> (x0 & 7), m1 = 255 << (7 - ((x1 - 1) & 7)) & 255;
    for (i64 r = y0; r < y1; r++) {
        const u8 *sp = s->b + (r - y) * s->n;
        u8 *dp = d->b + r * d->n;
        for (int k = k0; k <= k1; k++) {
            i64 sx = k * 8ll - x, i = sx >> 3;
            u32 a = i >= 0 && i < s->n ? sp[i] : 0, b = i + 1 >= 0 && i + 1 < s->n ? sp[i + 1] : 0;
            u8 v = (a << 8 | b) >> (8 - (sx & 7)), m = (k == k0 ? m0 : 255) & (k == k1 ? m1 : 255), o = dp[k];
            u8 n = op == C_OR ? o | v : op == C_AND ? o & v : op == C_XOR ? o ^ v : op == C_XNOR ? ~(o ^ v) : v;
            dp[k] = (o & ~m) | (n & m);
        }
    }
}

static int bm_at(const struct bm *b, i64 x, i64 y) {
    return x < 0 || y < 0 || x >= b->w || y >= b->h ? 0 : b->b[y * b->n + (x >> 3)] >> (7 - (x & 7)) & 1;
}
static void row_out(const struct bm *b, i64 x, i64 y, int n, u8 *out) {  // pixels as bytes, 0 outside
    memset(out, 0, n);
    if (y < 0 || y >= b->h) return;
    const u8 *p = b->b + y * b->n;
    for (i64 i = MAX(0, -x), e = MIN((i64)n, b->w - x); i < e; i++) out[i] = p[(x + i) >> 3] >> (7 - ((x + i) & 7)) & 1;
}
static void row_in(struct bm *b, int y, const u8 *in) {
    u8 *p = b->b + (size_t)y * b->n;
    int x = 0;
    for (; x + 8 <= b->w; x += 8, in += 8)
        *p++ = in[0] << 7 | in[1] << 6 | in[2] << 5 | in[3] << 4 | in[4] << 3 | in[5] << 2 | in[6] << 1 | in[7];
    for (int k = 7; x < b->w; x++, k--) *p |= *in++ << k;
}

// ---- pictures point by point
// ------------------------------------------------------------------------------------------------- what is known
// around a point: some to the left of it, a row of n1 points above up to x + e1, one of n2 above that; the ones in "at"
// can be moved by the file
static const struct around {
    u8 n0, n1, e1, n2, e2, nat, bit[12];
    i8 at[24];
    u16 same;
} AROUND[5] = { { 4, 7, 3, 5, 2, 4, { 4, 10, 11, 15 }, { 3, -1, -3, -1, 2, -2, -2, -2 }, 0x9B25 },
    { 3, 6, 3, 4, 2, 1, { 3 }, { 3, -1 }, 0x0795 }, { 2, 5, 2, 3, 1, 1, { 2 }, { 2, -1 }, 0x00E5 },
    { 4, 6, 2, 0, 0, 1, { 4 }, { 2, -1 }, 0x0195 },
    { 4, 7, 3, 5, 2, 12, { 1, 13, 9, 14, 12, 5, 2, 3, 11, 4, 15, 10 },
        { -2, 0, 0, -2, -2, -1, -1, -2, 1, -2, 2, -1, -3, 0, -4, 0, 2, -2, 3, -1, -2, -2, -3, -1 }, 0x9B25 } };

struct gen {
    int kind;   // of AROUND
    bool same;  // rows can be marked as the same as the one above
    i8 at[24];
    const struct bm *skip;
};

static void generic(struct jb *j, struct mq *q, u8 *cx, const struct gen *g, struct bm *o) {
    const struct around t = AROUND[g->kind];
    int w = o->w, same = 0;
    u8 *mem = calloc(4, w + 16), *a = mem + 8, *b = a + w + 16, *c = b + w + 16, *not= c + w + 16;
    if (!mem) abort();
    u32 m0 = (1 << t.n0) - 1, m1 = (1 << t.n1) - 1, m2 = (1 << t.n2) - 1, moved = 0;
    int s2 = t.n0 + t.n1;
    if (memcmp(g->at, t.at, t.nat * 2))
        for (int k = 0; k < t.nat; k++) moved |= 1 << t.bit[k];
    for (int y = 0; y < o->h && !j->bad; y++) {
        if (q->over > 64 || j->d->stop) wrong(j);
        if (g->same && (same ^= mq_bit(q, &cx[t.same]))) {
            memcpy(c, b, w);
        } else {
            u32 w0 = 0, w1 = 0, w2 = 0;
            if (g->skip) row_out(g->skip, 0, y, w, not);
            for (int k = 0; k < t.e1; k++) w1 = w1 << 1 | b[k];
            for (int k = 0; k < t.e2; k++) w2 = w2 << 1 | a[k];
            for (int x = 0; x < w; x++) {
                w1 = (w1 << 1 | b[x + t.e1]) & m1, w2 = (w2 << 1 | a[x + t.e2]) & m2;
                u32 ctx = w0 | w1 << t.n0 | w2 << s2;
                if (moved) {
                    ctx &= ~moved;
                    for (int k = 0; k < t.nat; k++) {
                        int ax = x + g->at[2 * k], ay = g->at[2 * k + 1];
                        if (ay ? ay < 0 && bm_at(o, ax, y + ay) : ax >= 0 && ax < x && c[ax]) ctx |= 1 << t.bit[k];
                    }
                }
                int v = not[x] ? 0 : mq_bit(q, &cx[ctx]);
                c[x] = v, w0 = (w0 << 1 | v) & m0;
            }
        }
        row_in(o, y, c);
        u8 *s = a;
        a = b, b = c, c = s;
    }
    free(mem);
}

static void refine(struct jb *j, struct mq *q, u8 *cx, int kind, bool same, const i8 *at, const struct bm *ref, i64 dx,
    i64 dy, struct bm *o) {
    int w = o->w, on = 0, n = w + 8;
    u8 *mem = calloc(5, n), *up = mem + 1, *c = up + n, *r0 = c + n, *r1 = r0 + n, *r2 = r1 + n;
    if (!mem) abort();
    bool moved = !kind && !(at[0] == -1 && at[1] == -1 && at[2] == -1 && at[3] == -1);
    row_out(ref, -dx - 1, -dy - 1, w + 2, r0 - 1), row_out(ref, -dx - 1, -dy, w + 2, r1 - 1);
    for (int y = 0; y < o->h && !j->bad; y++) {
        if (q->over > 64 || j->d->stop) wrong(j);
        row_out(ref, -dx - 1, y - dy + 1, w + 2, r2 - 1);
        if (same) on ^= mq_bit(q, &cx[kind ? 0x80 : 0x100]);
        u32 u = up[0], a = r0[-1] << 1 | r0[0], m = r1[-1] << 1 | r1[0], b = r2[-1] << 1 | r2[0], last = 0;
        for (int x = 0; x < w; x++) {
            u = (u << 1 | up[x + 1]) & 7, a = (a << 1 | r0[x + 1]) & 7, m = (m << 1 | r1[x + 1]) & 7,
            b = (b << 1 | r2[x + 1]) & 7;
            if (on && a == m && m == b && (m == 0 || m == 7)) last = m & 1;
            else {
                u32 ctx = kind ? last | u << 1 | (b & 3) << 4 | m << 6 | (a >> 1 & 1) << 9
                               : last | u << 1 | b << 4 | m << 7 | a << 10;
                if (moved) {
                    ctx &= ~0x1008u;
                    int ax = x + at[0];
                    if (at[1] ? at[1] < 0 && bm_at(o, ax, y + at[1]) : ax >= 0 && ax < x && c[ax]) ctx |= 8;
                    if (bm_at(ref, x - dx + at[2], y - dy + at[3])) ctx |= 0x1000;
                }
                last = mq_bit(q, &cx[ctx]);
            }
            c[x] = last;
        }
        row_in(o, y, c);
        u8 *s = up;
        up = c, c = s, up[w] = 0;
        s = r0, r0 = r1, r1 = r2, r2 = s;
    }
    free(mem);
}

// ---- numbers
// -----------------------------------------------------------------------------------------------------------------
static int number(struct mq *q, u8 *cx) {
    static const struct {
        u8 n;
        u16 add;
    } R[6] = { { 2, 0 }, { 4, 4 }, { 6, 20 }, { 8, 84 }, { 12, 340 }, { 32, 4436 } };
    u32 prev = 1;
#define BIT()                                                                \
    ({                                                                       \
        int b_ = mq_bit(q, &cx[prev]);                                       \
        prev = prev < 256 ? prev << 1 | b_ : ((prev << 1 | b_) & 511) | 256; \
        b_;                                                                  \
    })
    int s = BIT(), k = 0;
    while (k < 5 && BIT()) k++;
    i64 v = 0;
    for (int i = 0; i < R[k].n; i++) v = v << 1 | BIT();
#undef BIT
    v = MIN(v + R[k].add, INT_MAX);
    return s ? v ? -v : OOB : v;
}
static u32 letter(struct mq *q, u8 *cx, int n) {
    u32 p = 1;
    for (int i = 0; i < n; i++) p = p << 1 | mq_bit(q, &cx[p]);
    return p - (1u << n);
}

static struct huff *huff_new(struct jb *j, const struct hline *l, int n) {
    struct huff *h = mem_get(&j->m, sizeof(*h));
    *h = (struct huff){ .n = n, .l = mem_get(&j->m, n * sizeof(*l)), .order = mem_get(&j->m, n * sizeof(int)) };
    memcpy(h->l, l, n * sizeof(*l));
    int at = 0;
    for (int k = 1; k <= 32; k++)
        for (int i = 0; i < n; i++)
            if (l[i].len == k) h->order[at++] = i, h->count[k]++;
    return h;
}

// tables B.1 to B.15: bits of the code, bits behind it, the first number
static const struct hline STD[] = { { 1, 4, 0 }, { 2, 8, 16 }, { 3, 16, 272 }, { 3, 32, 65808 }, { 0 },    //
    { 1, 0, 0 }, { 2, 0, 1 }, { 3, 0, 2 }, { 4, 3, 3 }, { 5, 6, 11 }, { 6, 32, 75 }, { 6, 34, 0 }, { 0 },  //
    { 8, 8, -256 }, { 1, 0, 0 }, { 2, 0, 1 }, { 3, 0, 2 }, { 4, 3, 3 }, { 5, 6, 11 }, { 8, 33, -257 }, { 7, 32, 75 },
    { 6, 34, 0 }, { 0 },                                                                     //
    { 1, 0, 1 }, { 2, 0, 2 }, { 3, 0, 3 }, { 4, 3, 4 }, { 5, 6, 12 }, { 5, 32, 76 }, { 0 },  //
    { 7, 8, -255 }, { 1, 0, 1 }, { 2, 0, 2 }, { 3, 0, 3 }, { 4, 3, 4 }, { 5, 6, 12 }, { 7, 33, -256 }, { 6, 32, 76 },
    { 0 },  //
    { 5, 10, -2048 }, { 4, 9, -1024 }, { 4, 8, -512 }, { 4, 7, -256 }, { 5, 6, -128 }, { 5, 5, -64 }, { 4, 5, -32 },
    { 2, 7, 0 }, { 3, 7, 128 }, { 3, 8, 256 }, { 4, 9, 512 }, { 4, 10, 1024 }, { 6, 33, -2049 }, { 6, 32, 2048 },
    { 0 },  //
    { 4, 9, -1024 }, { 3, 8, -512 }, { 4, 7, -256 }, { 5, 6, -128 }, { 5, 5, -64 }, { 4, 5, -32 }, { 4, 5, 0 },
    { 5, 5, 32 }, { 5, 6, 64 }, { 4, 7, 128 }, { 3, 8, 256 }, { 3, 9, 512 }, { 3, 10, 1024 }, { 5, 33, -1025 },
    { 5, 32, 2048 }, { 0 },  //
    { 8, 3, -15 }, { 9, 1, -7 }, { 8, 1, -5 }, { 9, 0, -3 }, { 7, 0, -2 }, { 4, 0, -1 }, { 2, 1, 0 }, { 5, 0, 2 },
    { 6, 0, 3 }, { 3, 4, 4 }, { 6, 1, 20 }, { 4, 4, 22 }, { 4, 5, 38 }, { 5, 6, 70 }, { 5, 7, 134 }, { 6, 7, 262 },
    { 7, 8, 390 }, { 6, 10, 646 }, { 9, 33, -16 }, { 9, 32, 1670 }, { 2, 34, 0 }, { 0 },  //
    { 8, 4, -31 }, { 9, 2, -15 }, { 8, 2, -11 }, { 9, 1, -7 }, { 7, 1, -5 }, { 4, 1, -3 }, { 3, 1, -1 }, { 3, 1, 1 },
    { 5, 1, 3 }, { 6, 1, 5 }, { 3, 5, 7 }, { 6, 2, 39 }, { 4, 5, 43 }, { 4, 6, 75 }, { 5, 7, 139 }, { 5, 8, 267 },
    { 6, 8, 523 }, { 7, 9, 779 }, { 6, 11, 1291 }, { 9, 33, -32 }, { 9, 32, 3339 }, { 2, 34, 0 }, { 0 },  //
    { 7, 4, -21 }, { 8, 0, -5 }, { 7, 0, -4 }, { 5, 0, -3 }, { 2, 2, -2 }, { 5, 0, 2 }, { 6, 0, 3 }, { 7, 0, 4 },
    { 8, 0, 5 }, { 2, 6, 6 }, { 5, 5, 70 }, { 6, 5, 102 }, { 6, 6, 134 }, { 6, 7, 198 }, { 6, 8, 326 }, { 6, 9, 582 },
    { 6, 10, 1094 }, { 7, 11, 2118 }, { 8, 33, -22 }, { 8, 32, 4166 }, { 2, 34, 0 }, { 0 },  //
    { 1, 0, 1 }, { 2, 1, 2 }, { 4, 0, 4 }, { 4, 1, 5 }, { 5, 1, 7 }, { 5, 2, 9 }, { 6, 2, 13 }, { 7, 2, 17 },
    { 7, 3, 21 }, { 7, 4, 29 }, { 7, 5, 45 }, { 7, 6, 77 }, { 7, 32, 141 }, { 0 },  //
    { 1, 0, 1 }, { 2, 0, 2 }, { 3, 1, 3 }, { 5, 0, 5 }, { 5, 1, 6 }, { 6, 1, 8 }, { 7, 0, 10 }, { 7, 1, 11 },
    { 7, 2, 13 }, { 7, 3, 17 }, { 7, 4, 25 }, { 8, 5, 41 }, { 8, 32, 73 }, { 0 },  //
    { 1, 0, 1 }, { 3, 0, 2 }, { 4, 0, 3 }, { 5, 0, 4 }, { 4, 1, 5 }, { 3, 3, 7 }, { 6, 1, 15 }, { 6, 2, 17 },
    { 6, 3, 21 }, { 6, 4, 29 }, { 6, 5, 45 }, { 7, 6, 77 }, { 7, 32, 141 }, { 0 },  //
    { 3, 0, -2 }, { 3, 0, -1 }, { 1, 0, 0 }, { 3, 0, 1 }, { 3, 0, 2 }, { 0 },       //
    { 7, 4, -24 }, { 6, 2, -8 }, { 5, 1, -4 }, { 4, 0, -2 }, { 3, 0, -1 }, { 1, 0, 0 }, { 3, 0, 1 }, { 4, 0, 2 },
    { 5, 1, 3 }, { 6, 2, 5 }, { 7, 4, 9 }, { 7, 33, -25 }, { 7, 32, 25 }, { 0 } };

static const struct huff *std_table(struct jb *j, int k) {  // from 1
    if (j->std[k]) return j->std[k];
    const struct hline *l = STD;
    for (int i = 1; i < k; i++) {
        while (l->len) l++;
        l++;
    }
    int n = 0;
    while (l[n].len) n++;
    return j->std[k] = huff_new(j, l, n);
}
static const struct huff *own_table(struct jb *j) {  // the next of those the file brings along
    for (; j->table < j->nref; j->table++)
        if (j->ref[j->table]->codes) return j->ref[j->table++]->codes;
    return wrong(j), std_table(j, 1);
}

static int huff_get(struct jb *j, struct bits *b, const struct huff *h) {
    u32 code = 0, first = 0;
    int at = 0;
    for (int len = 1; len <= 32; len++) {
        code |= get(b, 1);
        if (b->over) break;
        u32 c = h->count[len];
        if (code - first < c) {
            const struct hline *l = &h->l[h->order[at + code - first]];
            if (l->more == 34) return OOB;
            if (l->more >= 32) {
                i64 v = get(b, 32);
                v = l->more == 33 ? l->from - v : l->from + v;
                return CLAMP(v, -INT_MAX, INT_MAX);
            }
            return l->from + (i32)get(b, l->more);
        }
        at += c, first = (first + c) << 1, code <<= 1;
    }
    return wrong(j), 0;
}

static struct huff *huff_read(struct jb *j, struct bits *b) {  // a table of the file's own
    int fl = get(b, 8), ps = (fl >> 1 & 7) + 1, rs = (fl >> 4 & 7) + 1, n = 0, cap = 64;
    i64 low = (i32)get(b, 32), high = (i32)get(b, 32), at = low;
    struct hline *l = malloc(cap * sizeof(*l));
    while (at < high && !b->over && n < 65536) {
        if (n + 4 > cap) l = realloc(l, (cap *= 2) * sizeof(*l));
        if (!l) abort();
        int len = get(b, ps), more = get(b, rs);
        if (more > 32) wrong(j), more = 0;
        l[n++] = (struct hline){ len, more, at };
        at += 1ll << more;
    }
    int len = get(b, ps);
    l[n++] = (struct hline){ len, 33, low - 1 };
    len = get(b, ps), l[n++] = (struct hline){ len, 32, MIN(at, INT_MAX) };
    if (fl & 1) len = get(b, ps), l[n++] = (struct hline){ len, 34, 0 };
    struct huff *h = huff_new(j, l, n);
    free(l);
    return h;
}

// ---- type
// ------------------------------------------------------------------------------------------------------------------------
struct type {
    bool fine, turned;  // letters can be refined; rows run downwards
    int strip, corner, op, gap, kind, idlen, nsym;
    u32 count;
    i8 at[4];
    const struct huff *fs, *ds, *dt, *rdw, *rdh, *rdx, *rdy, *size, *ids;
    struct bm *const *sym;
};

static int val(struct jb *j, struct mq *q, u8 *cx, struct bits *b, const struct huff *h) {
    return q ? number(q, cx) : huff_get(j, b, h);
}

// a letter that is refined; its data in Huffman code are arithmetic nevertheless
static struct bm *refined(struct jb *j, struct mq *q, struct bits *b, const struct huff *size, u8 *gr, int kind,
    const i8 *at, const struct bm *g, i64 w, i64 h, i64 dx, i64 dy) {
    struct mq own;
    struct bm *o = bm_new(j, w, h);
    if (!o) return NULL;
    if (q) return refine(j, q, gr, kind, false, at, g, dx, dy, o), o;
    int n = huff_get(j, b, size);
    whole(b);
    if (n < 0 || j->bad) return wrong(j), NULL;
    mq_open(&own, b->p, b->p + MIN((size_t)n, (size_t)(b->e - b->p)));
    refine(j, &own, gr, kind, false, at, g, dx, dy, o);
    skip(b, n);
    return o;
}

static void type_region(
    struct jb *j, const struct type *t, struct mq *q, struct bits *b, struct ints *c, u8 *gr, struct bm *o) {
    i64 strip = -((i64)val(j, q, c->dt, b, t->dt) << t->strip), first = 0, s = 0;
    u32 n = 0;
    while (n < t->count && !j->bad) {
        strip += (i64)val(j, q, c->dt, b, t->dt) << t->strip;
        for (bool head = true; !j->bad; head = false) {
            int v = head ? val(j, q, c->fs, b, t->fs) : val(j, q, c->ds, b, t->ds);
            if (v == OOB) {
                if (head) wrong(j);
                break;
            }
            if (head) s = first += v;
            else s += (i64)v + t->gap;
            if (n >= t->count) break;
            if (j->d->stop || (q && q->over > 64) || llabs(s) > INT_MAX || llabs(strip) > 1ll << 40) wrong(j);
            i64 at = strip + (t->strip ? q ? number(q, c->it) : (int)get(b, t->strip) : 0);
            u32 id = q ? letter(q, c->id, t->idlen) : t->ids ? (u32)huff_get(j, b, t->ids) : get(b, t->idlen);
            bool fine = t->fine && (q ? number(q, c->ri) : (int)get(b, 1));
            if (id >= (u32)t->nsym || !t->sym[id]) wrong(j);
            if (j->bad) return;
            const struct bm *g = t->sym[id];
            if (fine) {
                i64 dw = val(j, q, c->rdw, b, t->rdw), dh = val(j, q, c->rdh, b, t->rdh),
                    dx = val(j, q, c->rdx, b, t->rdx), dy = val(j, q, c->rdy, b, t->rdy);
                if (!(g = refined(j, q, b, t->size, gr, t->kind, t->at, g, g->w + dw, g->h + dh, (dw >> 1) + dx,
                          (dh >> 1) + dy)))
                    return;
            }
            bool right = t->corner & 2, top = t->corner & 1;
            if (!t->turned && right) s += g->w - 1;
            if (t->turned && !top) s += g->h - 1;
            bm_put(o, g, (t->turned ? at : s) - (right ? g->w - 1 : 0), (t->turned ? s : at) - (top ? 0 : g->h - 1),
                t->op);
            if (!t->turned && !right) s += g->w - 1;
            if (t->turned && top) s += g->h - 1;
            n++;
        }
    }
}

static int bits_for(u32 n) {
    int k = 0;
    while (k < 31 && (1u << k) < n) k++;
    return k;
}
static struct ints *ints_new(struct jb *j, int idlen) {
    if (idlen > 22) return wrong(j), NULL;
    struct ints *c = mem_get(&j->m, sizeof(*c));
    memset(c, 0, sizeof(*c));
    c->id = mem_get(&j->m, 1u << idlen), memset(c->id, 0, 1u << idlen);
    return c;
}
static void places(struct bits *b, i8 *at, int n) {
    for (int i = 0; i < n; i++) at[i] = get(b, 8);
}
static u8 *contexts(struct jb *j, const u8 *from, size_t n) {
    u8 *p = mem_get(&j->m, n);
    if (from) memcpy(p, from, n);
    else memset(p, 0, n);
    return p;
}

static struct bm **letters(struct jb *j, u32 more, u32 *n) {  // of all dictionaries that are named; room for some more
    u64 all = 0;
    for (int i = 0; i < j->nref; i++)
        if (!j->ref[i]->type) all += j->ref[i]->nsym;
    if (all + more > 1 << 22) return wrong(j), NULL;
    struct bm **s = mem_get(&j->m, (all + more + 1) * sizeof(*s));
    *n = 0;
    for (int i = 0; i < j->nref; i++)
        if (!j->ref[i]->type)
            for (int k = 0; k < j->ref[i]->nsym; k++) s[(*n)++] = j->ref[i]->sym[k];
    memset(s + *n, 0, (more + 1) * sizeof(*s));
    return s;
}

static void dictionary_of(struct jb *j, struct seg *s, struct bits *b) {
    int fl = get(b, 16);
    bool huff = fl & 1, fine = fl & 2;
    struct gen g = { .kind = fl >> 10 & 3 };
    struct type t = { .fine = true, .corner = 1, .kind = fl >> 12 & 1, .at = { -1, -1, -1, -1 } };
    const struct huff *hh = NULL, *hw = NULL, *hsize = NULL, *hn = NULL;
    if (huff) {
        hh = (fl >> 2 & 3) == 0 ? std_table(j, 4) : (fl >> 2 & 3) == 1 ? std_table(j, 5) : own_table(j);
        hw = (fl >> 4 & 3) == 0 ? std_table(j, 2) : (fl >> 4 & 3) == 1 ? std_table(j, 3) : own_table(j);
        hsize = fl & 64 ? own_table(j) : std_table(j, 1);
        hn = fl & 128 ? own_table(j) : std_table(j, 1);
        t.fs = std_table(j, 6), t.ds = std_table(j, 8), t.dt = std_table(j, 11), t.size = std_table(j, 1);
        t.rdw = t.rdh = t.rdx = t.rdy = std_table(j, 15);
    } else places(b, g.at, g.kind ? 2 : 8);
    if (fine && !t.kind) places(b, t.at, 4);
    u32 out = get(b, 32), fresh = get(b, 32), in;
    if (b->over || j->bad || fresh > 1 << 22) return (void)wrong(j);
    struct bm **sym = letters(j, fresh, &in);
    if (!sym) return;
    t.sym = sym, t.idlen = MAX(bits_for(in + fresh), huff);
    struct seg *last = NULL;
    for (int i = 0; i < j->nref; i++)
        if (!j->ref[i]->type) last = j->ref[i];
    bool again = fl & 256 && last;
    u8 *gb = huff ? NULL : contexts(j, again ? last->gb : NULL, 65536),
       *gr = fine ? contexts(j, again ? last->gr : NULL, 8192) : NULL;
    struct ints *c = ints_new(j, t.idlen);
    struct {
        u8 h[512], w[512], n[512], out[512];
    } *x = (void *)contexts(j, NULL, sizeof(*x));
    struct mq arith, *q = huff ? NULL : &arith;
    if (!c) return;
    if (q) mq_open(q, b->p, b->e);
    int *wide = huff && !fine ? mem_get(&j->m, (fresh + 1) * sizeof(int)) : NULL;
    i64 h = 0;
    for (u32 n = 0; n < fresh && !j->bad;) {
        i64 w = 0, all = 0;
        u32 from = n;
        h += val(j, q, x->h, b, hh);
        if (h < 0 || h > 1 << 20) wrong(j);
        while (!j->bad) {
            int v = val(j, q, x->w, b, hw);
            if (v == OOB) break;
            w += v, all += w;
            if (n >= fresh || w < 0 || w > 1 << 20 || all > 1 << 24 || (q && q->over > 64) || j->d->stop)
                return (void)wrong(j);
            if (wide) wide[n] = w;
            else if (!fine) {
                if ((sym[in + n] = bm_new(j, w, h))) generic(j, q, gb, &g, sym[in + n]);
            } else {
                int k = val(j, q, x->n, b, hn);
                t.nsym = in + n;
                if (k == 1) {
                    u32 id = q ? letter(q, c->id, t.idlen) : get(b, t.idlen);
                    i64 dx = val(j, q, c->rdx, b, t.rdx), dy = val(j, q, c->rdy, b, t.rdy);
                    if (id >= in + n || !sym[id]) return (void)wrong(j);
                    sym[in + n] = refined(j, q, b, t.size, gr, t.kind, t.at, sym[id], w, h, dx, dy);
                } else if (k > 1) {
                    struct bm *o = bm_new(j, w, h);
                    if (!o) return;
                    t.count = k, type_region(j, &t, q, b, c, gr, o), sym[in + n] = o;
                } else wrong(j);
            }
            n++;
        }
        if (wide && !j->bad) {  // all letters of one height in one picture
            int size = huff_get(j, b, hsize);
            whole(b);
            struct bm *o = bm_new(j, all, h), *one;
            if (!o || size < 0) return (void)wrong(j);
            size_t left = b->e - b->p;
            if (!size) size = MIN(left, (size_t)o->n * o->h), memcpy(o->b, b->p, size);
            else fax_bitmap(b->p, MIN(left, (size_t)size), o->b, o->w, o->h, o->n);
            skip(b, size);
            i64 at = 0;
            for (u32 k = from; k < n && (one = bm_new(j, wide[k], h)); at += wide[k++])
                bm_put(one, o, -at, 0, C_REPLACE), sym[in + k] = one;
        }
    }
    s->sym = mem_get(&j->m, (MIN(out, in + fresh) + 1) * sizeof(*s->sym));
    int idle = 0;
    bool on = false;
    for (u32 i = 0; i < in + fresh && !j->bad; on = !on) {
        i64 run = val(j, q, x->out, b, std_table(j, 1));
        idle = run ? 0 : idle + 1;
        if (run < 0 || run > in + fresh - i || idle > 4) return (void)wrong(j);
        for (int k = 0; k < run && on && (u32)s->nsym < out; k++) s->sym[s->nsym++] = sym[i + k];
        i += run;
    }
    if (fl & 512) s->gb = gb, s->gr = gr;
}

// ---- regions
// ----------------------------------------------------------------------------------------------------------------------
struct region {
    i64 w, h, x, y;
    int op;
};
static struct region region_of(struct bits *b) {
    struct region r;
    r.w = get(b, 32), r.h = get(b, 32), r.x = (i32)get(b, 32), r.y = (i32)get(b, 32),
    r.op = MIN(get(b, 8) & 7, C_REPLACE);
    return r;
}

static void paint(struct bm *b, u8 v) { memset(b->b, v ? 255 : 0, (size_t)b->n * b->h); }

static struct bm *text_of(struct jb *j, struct bits *b, const struct region *r) {
    int fl = get(b, 16), hf = 0;
    bool huff = fl & 1;
    struct type t = { .fine = fl & 2,
        .strip = fl >> 2 & 3,
        .corner = fl >> 4 & 3,
        .turned = fl & 64,
        .op = fl >> 7 & 3,
        .kind = fl >> 15 & 1,
        .at = { -1, -1, -1, -1 } };
    t.gap = (fl >> 10 & 31) - (fl >> 14 & 1) * 32;
    if (huff) hf = get(b, 16);
    if (t.fine && !t.kind) places(b, t.at, 4);
    t.count = get(b, 32);
    u32 n;
    struct bm **sym = letters(j, 0, &n);
    if (!sym || b->over) return NULL;
    t.sym = sym, t.nsym = n, t.idlen = bits_for(n);
    if (huff) {
#define PICK(at, a, b_, c)                                 \
    ((hf >> at & 3) == 0                ? std_table(j, a)  \
            : (hf >> at & 3) == 1 && b_ ? std_table(j, b_) \
            : (hf >> at & 3) == 2 && c  ? std_table(j, c)  \
                                        : own_table(j))
        t.fs = PICK(0, 6, 7, 0), t.ds = PICK(2, 8, 9, 10), t.dt = PICK(4, 11, 12, 13);
        t.rdw = PICK(6, 14, 15, 0), t.rdh = PICK(8, 14, 15, 0), t.rdx = PICK(10, 14, 15, 0),
        t.rdy = PICK(12, 14, 15, 0);
#undef PICK
        t.size = hf >> 14 & 1 ? own_table(j) : std_table(j, 1);
        // the codes of the letters are written as lengths, those in codes of their own
        struct hline l35[35], *l = mem_get(&j->m, (n + 1) * sizeof(*l));
        for (int i = 0; i < 35; i++) l35[i] = (struct hline){ get(b, 4), 0, i };
        struct huff *runs = huff_new(j, l35, 35);
        for (u32 i = 0; i < n && !j->bad;) {
            int v = huff_get(j, b, runs), len = v < 32 ? v : 0, k = 1;
            if (v == 32) k = get(b, 2) + 3, len = i ? l[i - 1].len : 0;
            else if (v == 33) k = get(b, 3) + 3;
            else if (v == 34) k = get(b, 7) + 11;
            for (; k-- && i < n; i++) l[i] = (struct hline){ len, 0, i };
        }
        if (j->bad) return NULL;
        whole(b);
        t.ids = huff_new(j, l, n);
    }
    struct bm *o = bm_new(j, r->w, r->h);
    struct ints *c = ints_new(j, huff ? 0 : t.idlen);
    if (!o || !c || j->bad) return NULL;
    if (fl >> 9 & 1) paint(o, 1);
    struct mq q;
    if (!huff) mq_open(&q, b->p, b->e);
    type_region(j, &t, huff ? NULL : &q, b, c, t.fine ? contexts(j, NULL, 8192) : NULL, o);
    return o;
}

static struct bm *generic_of(struct jb *j, struct bits *b, const struct region *r) {
    int fl = get(b, 8);
    struct gen g = { .kind = fl >> 1 & 3, .same = fl & 8 };
    if (!g.kind && fl & 16) g.kind = 4;
    if (!(fl & 1)) places(b, g.at, g.kind == 0 ? 8 : g.kind == 4 ? 24 : 2);
    struct bm *o = bm_new(j, r->w, r->h);
    if (!o || b->over) return NULL;
    if (fl & 1) return fax_bitmap(b->p, b->e - b->p, o->b, o->w, o->h, o->n), o;
    struct mq q;
    mq_open(&q, b->p, b->e);
    generic(j, &q, contexts(j, NULL, 65536), &g, o);
    return o;
}

static struct bm *refined_of(struct jb *j, struct bits *b, const struct region *r) {
    int fl = get(b, 8);
    i8 at[4] = { -1, -1, -1, -1 };
    if (!(fl & 1)) places(b, at, 4);
    struct bm *o = bm_new(j, r->w, r->h);
    const struct bm *ref = &j->page;
    i64 dx = -r->x, dy = -r->y;
    for (int i = 0; i < j->nref; i++)
        if (j->ref[i]->pic) ref = j->ref[i]->pic, dx = dy = 0;
    if (!o || b->over) return NULL;
    struct mq q;
    mq_open(&q, b->p, b->e);
    refine(j, &q, contexts(j, NULL, 8192), fl & 1, fl & 2, at, ref, dx, dy, o);
    return o;
}

static void patterns_of(struct jb *j, struct seg *s, struct bits *b) {
    int fl = get(b, 8), w = get(b, 8), h = get(b, 8);
    u32 most = get(b, 32);
    if (!w || !h || most > 65535 || b->over) return (void)wrong(j);
    struct bm *o = bm_new(j, (most + 1ll) * w, h), *one;
    if (!o) return;
    struct gen g = { .kind = fl >> 1 & 3, .at = { -w, 0, -3, -1, 2, -2, -2, -2 } };
    if (fl & 1) fax_bitmap(b->p, b->e - b->p, o->b, o->w, o->h, o->n);
    else {
        struct mq q;
        mq_open(&q, b->p, b->e);
        generic(j, &q, contexts(j, NULL, 65536), &g, o);
    }
    s->sym = mem_get(&j->m, (most + 1) * sizeof(*s->sym));
    for (u32 k = 0; k <= most && (one = bm_new(j, w, h)); k++)
        bm_put(one, o, -(i64)k * w, 0, C_REPLACE), s->sym[s->nsym++] = one;
}

static struct bm *halftone_of(struct jb *j, struct bits *b, const struct region *r) {
    int fl = get(b, 8);
    i64 gw = get(b, 32), gh = get(b, 32), gx = (i32)get(b, 32), gy = (i32)get(b, 32), rx = get(b, 16), ry = get(b, 16);
    const struct seg *p = NULL;
    for (int i = 0; i < j->nref; i++)
        if (j->ref[i]->type == 16) p = j->ref[i];
    struct bm *o = bm_new(j, r->w, r->h), *plane = bm_new(j, gw, gh), *was = bm_new(j, gw, gh), *hide = NULL;
    if (!p || !p->nsym || !o || !plane || !was || gw * gh > MOST / 2 || b->over) return wrong(j), NULL;
    if (fl & 128) paint(o, 1);
    int pw = p->sym[0]->w, ph = p->sym[0]->h, bpp = bits_for(p->nsym);
#define PLACE(n, m, x, y) i64 x = (gx + m * ry + n * rx) >> 8, y = (gy + m * rx - n * ry) >> 8
    if (fl & 8 && (hide = bm_new(j, gw, gh)))
        for (i64 m = 0; m < gh; m++)
            for (i64 n = 0; n < gw; n++) {
                PLACE(n, m, x, y);
                if (x + pw <= 0 || x >= o->w || y + ph <= 0 || y >= o->h)
                    hide->b[m * hide->n + (n >> 3)] |= 128 >> (n & 7);
            }
    u16 *v = mem_get(&j->m, gw * gh * 2 + 2);
    memset(v, 0, gw * gh * 2);
    struct gen g = {
        .kind = fl >> 1 & 3, .at = { (fl >> 1 & 3) <= 1 ? 3 : 2, -1, -3, -1, 2, -2, -2, -2 }, .skip = hide
    };
    struct mq q;
    u8 *cx = fl & 1 ? NULL : contexts(j, NULL, 65536);
    if (cx) mq_open(&q, b->p, b->e);
    for (int k = bpp - 1; k >= 0 && !j->bad;
        k--) {  // one bit of every cell after the other, as the difference to the last one
        memset(plane->b, 0, (size_t)plane->n * plane->h);
        if (cx) generic(j, &q, cx, &g, plane);
        else skip(b, fax_bitmap(b->p, b->e - b->p, plane->b, plane->w, plane->h, plane->n));
        for (size_t i = 0; i < (size_t)plane->n * plane->h; i++) plane->b[i] ^= was->b[i];
        for (i64 m = 0; m < gh; m++)
            for (i64 n = 0; n < gw; n++) v[m * gw + n] |= (plane->b[m * plane->n + (n >> 3)] >> (7 - (n & 7)) & 1) << k;
        struct bm *t = was;
        was = plane, plane = t;
    }
    for (i64 m = 0; m < gh; m++)
        for (i64 n = 0; n < gw; n++) {
            PLACE(n, m, x, y);
            bm_put(o, p->sym[MIN(v[m * gw + n], p->nsym - 1)], x, y, MIN(fl >> 4 & 7, C_REPLACE));
        }
#undef PLACE
    return o;
}

// ---- the page
// --------------------------------------------------------------------------------------------------------------------
static bool taller(struct jb *j, i64 h) {
    if (h <= j->page.h) return true;
    if (h > 1 << 24 || h * j->page.n > MOST) return wrong(j);
    size_t had = (size_t)j->page.n * j->page.h, want = (size_t)j->page.n * h;
    if (want > j->room) {
        size_t room = j->grows ? MIN(want + want / 2, (size_t)MOST) : want;
        u8 *b = realloc(j->page.b, room + 1);
        if (!b) return wrong(j);
        j->page.b = b, j->room = room;
    }
    memset(j->page.b + had, j->paper, want - had);
    j->page.h = h;
    return true;
}

static void segment(struct jb *j, struct seg *s, struct bits b) {
    j->table = 0;
    int t = s->type;
    if (t == 48) {
        i64 w = get(&b, 32), h = get(&b, 32);
        skip(&b, 8);
        int fl = get(&b, 8), stripes = get(&b, 16);
        if (b.over || w < 1 || w > 1 << 24 || j->page.b) return (void)wrong(j);
        j->page.w = w, j->page.n = (w + 7) / 8, j->paper = fl & 4 ? 255 : 0, j->grows = h == 0xFFFFFFFF;
        taller(j, j->grows ? MAX(stripes & 0x7FFF, 1) : h);
    } else if (t == 0) dictionary_of(j, s, &b);
    else if (t == 16) patterns_of(j, s, &b);
    else if (t == 53) s->codes = huff_read(j, &b);
    else if (t == 50 && j->grows) {
        i64 h = get(&b, 32) + 1ll;
        if (h > j->page.h) taller(j, h);
        else if (!b.over) j->page.h = h;
    } else if (t == 4 || t == 6 || t == 7 || t == 20 || t == 22 || t == 23 || t == 36 || t == 38 || t == 39 ||
        t == 40 || t == 42 || t == 43) {
        struct region r = region_of(&b);
        size_t was = j->m.all;
        (void)was;
        if (b.over || !j->page.b) return (void)wrong(j);
        struct bm *o = t < 8 ? text_of(j, &b, &r)
            : t < 24         ? halftone_of(j, &b, &r)
            : t < 40         ? generic_of(j, &b, &r)
                             : refined_of(j, &b, &r);
        if (!o) return (void)wrong(j);
        if (!(t & 3)) s->pic = o;
        else {
            bool bad = j->bad;  // what was read before the mistake is shown
            if (j->grows && r.y + r.h > j->page.h) taller(j, r.y + r.h);
            bm_put(&j->page, o, r.x, r.y, r.op);
            j->bad |= bad;
        }
    }
}

static void segments(struct jb *j, const u8 *p, const u8 *e) {
    struct seg *none = mem_get(&j->m, sizeof(*none));
    *none = (struct seg){ .type = -1 };
    while (e - p >= 11 && !j->bad && !j->d->stop) {
        struct bits b = { p, e };
        struct seg *s = mem_get(&j->m, sizeof(*s));
        *s = (struct seg){ .num = get(&b, 32) };
        int fl = get(&b, 8), size = s->num <= 256 ? 8 : s->num <= 65536 ? 16 : 32;
        u32 n = get(&b, 3);
        if (n < 7) get(&b, 5);
        else n = get(&b, 29), skip(&b, (n + 8) / 8);
        if (n > (size_t)(b.e - b.p) / (size / 8)) break;
        j->ref = mem_get(&j->m, (n + 1) * sizeof(*j->ref)), j->nref = n;
        for (u32 i = 0; i < n; i++) {
            u32 num = get(&b, size);
            j->ref[i] = none;
            for (struct seg *k = j->segs; k; k = k->next)
                if (k->num == num) {
                    j->ref[i] = k;
                    break;
                }
        }
        get(&b, fl & 64 ? 32 : 8);
        u32 len = get(&b, 32);
        if (b.over) break;
        s->type = fl & 63;
        p = b.p;
        size_t left = e - p, used = len;
        if (len == 0xFFFFFFFF && s->type == 38 &&
            left > 18) {  // as long as it takes: the end has a mark and the number of rows
            u8 a = p[17] & 1 ? 0 : 0xFF, z = p[17] & 1 ? 0 : 0xAC, *own;
            size_t i = 18;
            while (i + 6 < left && !(p[i] == a && p[i + 1] == z)) i++;
            if (i + 6 > left) break;
            used = i + 6;
            own = mem_get(&j->m, used), memcpy(own, p, used);
            memcpy(own + 4, own + used - 4, 4);
            b.p = own, b.e = own + used - 4;
        } else b.e = p + MIN(used, left);
        segment(j, s, b);
        s->next = j->segs, j->segs = s;
        if (s->type == 49 || s->type == 51 || used >= left) break;
        p += used;
    }
}

struct jbpic {
    struct source s;
    struct bm page;
    int y;
};
static bool jb_row(struct source *s, u8 *out) {
    struct jbpic *p = (void *)s;
    if (p->y >= p->page.h) return false;
    const u8 *b = p->page.b + (size_t)p->y++ * p->page.n;
    for (int x = 0; x < p->page.w; x++) out[x] = !(b[x >> 3] >> (7 - (x & 7)) & 1);
    return true;
}
static void jb_close(struct source *s) { free(((struct jbpic *)s)->page.b); }

struct source *jbig2_open(struct pdfin *d, const u8 *b, size_t n, const struct obj *parms) {
    struct jb j = { .d = d };
    const struct obj *g = pd_get(d, parms, "JBIG2Globals");
    if (g->t == O_STREAM) {
        size_t k;
        u8 *t = pd_bytes(d, g, &k, 64 << 20);
        if (t) segments(&j, t, t + k), j.bad = false;
        free(t);
    }
    segments(&j, b, b + n);
    mem_free(&j.m);
    struct jbpic *p = j.page.b ? calloc(1, sizeof(*p)) : NULL;
    if (!p) return NULL;
    p->s = (struct source){ j.page.w, j.page.h, 1, false, jb_row, jb_close }, p->page = j.page;
    return &p->s;
}
