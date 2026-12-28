// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures row by row, see aura.h: JPEG (also progressive, also CMYK) and PNG. A large photo never has to be in memory
// as a whole: a JPEG file needs one line of its blocks, a PNG file two rows. A JPEG picture can come out at a half, a
// quarter or an eighth of its size, which also takes much less time.
#include "aura.h"
#include <emmintrin.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

struct huff {
    u16 fast[512];  // length << 8 | symbol for codes up to 9 bits
    short ac[512];  // value << 8 | run << 4 | all bits, when code and value fit into 9 bits
    u32 most[18];
    int delta[17];
    u8 val[256];
};

struct comp {
    int id, h, v, tq, td, ta, pred;
    int bw, bh;           // blocks in a line and in a column, with the filling
    int n, hs, vs;        // a block gives n x n pixels; how often each one is repeated
    int each;             // how many of the 64 numbers of a block are kept
    int stride, w, rows;  // w, rows: as much of it as belongs to the picture
    u8 *px;               // the line of blocks, below the last row of the line before
    short *coef;          // all numbers of a progressive picture
    float mul[64];
};

struct pixin {
    int w, h, turn;  // as it comes out; turn: how the camera was held, as image_turn() wants it
    // both
    const u8 *p, *e;
    int row;
    // JPEG
    bool jpeg, prog, stored, bad;
    int nc, hmax, vmax, mcu_w, mcu_h, down, restart, left, adobe, mark, bits, eobrun, line, unit;
    u64 buf;
    struct comp c[4];
    float q[4][64];
    struct huff dc[4], ac[4];
    u8 *up[4];
    bool mute;  // no mark says how the colours are mixed
    u32 *mix;
    // PNG
    int depth, kind, bpp, channels, stride;
    u8 *now, *was, *dict;
    u32 pal[256];
    int key[3];
    size_t from, to;     // what lies ready in dict
    const u8 *at, *end;  // of the present IDAT
    tinfl_decompressor *inf;
    tinfl_status st;
};

static const u8 ZZ[64 + 16] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38,
    31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63 };

// ---- JPEG: bits
// ------------------------------------------------------------------------------------------------------
static void refill(struct pixin *j) {
    while (j->bits <= 56) {
        int c = 0;
        if (!j->mark && j->p < j->e) {
            c = *j->p++;
            if (c == 0xFF) {
                const u8 *q = j->p;
                while (q < j->e && *q == 0xFF) q++;
                if (q < j->e && !*q) j->p = q + 1;
                else j->mark = q < j->e ? *q : 0xD9, j->p = q < j->e ? q + 1 : q, c = 0;  // zeros from here on
            }
        }
        j->buf |= (u64)c << (56 - j->bits);
        j->bits += 8;
    }
}

static inline int take(struct pixin *j, int n) {
    if (j->bits < n) refill(j);
    int v = n ? (int)(j->buf >> (64 - n)) : 0;
    j->buf <<= n, j->bits -= n;
    return v;
}

static inline int signed_(struct pixin *j, int n) {  // n bits as a number with a sign
    if (!n) return 0;
    int v = take(j, n);
    return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

static inline int symbol(struct pixin *j, const struct huff *h) {
    if (j->bits < 16) refill(j);
    int f = h->fast[j->buf >> 55];
    if (f) {
        j->buf <<= f >> 8, j->bits -= f >> 8;
        return f & 255;
    }
    u32 top = j->buf >> 48;
    int l = 10;
    while (l <= 16 && top >= h->most[l]) l++;
    if (l > 16) return j->bad = true, j->buf <<= 16, j->bits -= 16, 0;
    int v = h->val[((int)(j->buf >> (64 - l)) + h->delta[l]) & 255];
    j->buf <<= l, j->bits -= l;
    return v;
}

static bool table(struct huff *h, const u8 *count, const u8 *val, int n) {
    memset(h, 0, sizeof(*h));
    memcpy(h->val, val, n);
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        h->delta[l] = k - code;
        for (int i = 0; i < count[l - 1]; i++, k++, code++) {
            if (code >= 1 << l) return false;
            if (l <= 9)
                for (int f = code << (9 - l), e = f + (1 << (9 - l)); f < e; f++) h->fast[f] = l << 8 | val[k];
        }
        h->most[l] = (u32)code << (16 - l);
        code <<= 1;
    }
    h->most[17] = ~0u;
    for (int i = 0; i < 512; i++) {  // the value behind a short code is known at once as well
        int f = h->fast[i], l = f >> 8, r = f >> 4 & 15, s = f & 15;
        if (!f || !s || l + s > 9) continue;
        int v = (i << l & 511) >> (9 - s);
        if (v < 1 << (s - 1)) v += 1 - (1 << s);
        if (v >= -128 && v <= 127) h->ac[i] = v * 256 + r * 16 + l + s;
    }
    return true;
}

// ---- JPEG: blocks
// ------------------------------------------------------------------------------------------------------
static int block(
    struct pixin *j, struct comp *c, short *o) {  // a block of a plain picture; the place of its last number
    const struct huff *d = &j->dc[c->td], *a = &j->ac[c->ta];
    memset(o, 0, 128);
    int s = symbol(j, d), last = 0;
    if (s > 15) return j->bad = true, 0;
    c->pred += signed_(j, s);
    o[0] = c->pred;
    for (int k = 1; k < 64;) {
        if (j->bits < 32) refill(j);
        int f = a->ac[j->buf >> 55];
        if (f) {
            k += f >> 4 & 15;
            j->buf <<= f & 15, j->bits -= f & 15;
            o[last = ZZ[k++]] = f >> 8;
            continue;
        }
        int rs = symbol(j, a), r = rs >> 4;
        if (!(s = rs & 15)) {
            if (r < 15) break;
            k += 16;
            continue;
        }
        k += r;
        if (k > 63) return j->bad = true, last;
        o[last = ZZ[k++]] = signed_(j, s);
    }
    return last;
}

static void part(struct pixin *j, struct comp *c, short *o, int ss, int se, int ah,
    int al) {  // progressive: what a scan adds to a block
    if (!ss) {
        if (!ah) {
            int s = symbol(j, &j->dc[c->td]);
            if (s > 15) return (void)(j->bad = true);
            c->pred += signed_(j, s);
            o[0] = c->pred * (1 << al);
        } else if (take(j, 1)) o[0] |= 1 << al;
        return;
    }
    const struct huff *a = &j->ac[c->ta];
    if (!ah) {
        if (j->eobrun) return (void)j->eobrun--;
        for (int k = ss; k <= se;) {
            int rs = symbol(j, a), r = rs >> 4, s = rs & 15;
            if (!s) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1 + (r ? take(j, r) : 0);
                    return;
                }
                k += 16;
                continue;
            }
            k += r;
            if (k > 63) return (void)(j->bad = true);
            o[ZZ[k++]] = signed_(j, s) * (1 << al);
        }
        return;
    }
    int bit = 1 << al, k = ss;
    if (!j->eobrun)
        while (k <= se) {
            int rs = symbol(j, a), r = rs >> 4, s = rs & 15, v = 0;
            if (s) v = take(j, 1) ? bit : -bit;
            else if (r < 15) {
                j->eobrun = (1 << r) + (r ? take(j, r) : 0);
                break;
            }
            for (; k <= se; k++) {
                short *q = &o[ZZ[k]];
                if (*q) {
                    if (take(j, 1) && !(*q & bit)) *q += *q > 0 ? bit : -bit;
                } else if (!r--) {
                    if (v) *q = v;
                    k++;
                    break;
                }
            }
            if (j->bad) return;
        }
    if (j->eobrun) {
        for (; k <= se; k++) {
            short *q = &o[ZZ[k]];
            if (*q && take(j, 1) && !(*q & bit)) *q += *q > 0 ? bit : -bit;
        }
        j->eobrun--;
    }
}

typedef __m128 v4;
#define ADD        _mm_add_ps
#define SUB        _mm_sub_ps
#define MULK(a, k) _mm_mul_ps(a, _mm_set1_ps(k))

static inline void turn8(
    v4 *r) {  // one direction of the inverse cosine transform (Arai, Agui, Nakajima), four lines at once
    v4 a0 = ADD(r[0], r[4]), a1 = SUB(r[0], r[4]), a3 = ADD(r[2], r[6]),
       a2 = SUB(MULK(SUB(r[2], r[6]), 1.414213562f), a3);
    v4 e0 = ADD(a0, a3), e3 = SUB(a0, a3), e1 = ADD(a1, a2), e2 = SUB(a1, a2);
    v4 z13 = ADD(r[5], r[3]), z10 = SUB(r[5], r[3]), z11 = ADD(r[1], r[7]), z12 = SUB(r[1], r[7]);
    v4 o7 = ADD(z11, z13), t11 = MULK(SUB(z11, z13), 1.414213562f), z5 = MULK(ADD(z10, z12), 1.847759065f);
    v4 o6 = SUB(SUB(z5, MULK(z10, 2.613125930f)), o7), o5 = SUB(t11, o6),
       o4 = SUB(SUB(z5, MULK(z12, 1.082392200f)), o5);
    r[0] = ADD(e0, o7), r[7] = SUB(e0, o7), r[1] = ADD(e1, o6), r[6] = SUB(e1, o6);
    r[2] = ADD(e2, o5), r[5] = SUB(e2, o5), r[3] = ADD(e3, o4), r[4] = SUB(e3, o4);
}

static void idct(const struct comp *c, const short *o, int last, u8 *d, int stride) {
    int n = c->n;
    if (!last) {  // one colour
        int v = lrintf(o[0] * c->mul[0] * (n < 8 ? .125f : 1)) + 128;
        v = CLAMP(v, 0, 255);
        for (int y = 0; y < n; y++) memset(d + y * stride, v, n);
        return;
    }
    if (n < 8) {  // only the lower frequencies: a smaller block
        static const float K[3][4][4] = { { { 1 } }, { { .70710678f, .70710678f }, { .70710678f, -.70710678f } },
            { { .5f, .65328148f, .5f, .27059805f }, { .5f, .27059805f, -.5f, -.65328148f },
                { .5f, -.27059805f, -.5f, .65328148f }, { .5f, -.65328148f, .5f, -.27059805f } } };
        const float (*k)[4] = K[n == 4 ? 2 : n == 2 ? 1 : 0];
        float t[4][4], s = n / 8.f;
        for (int y = 0; y < n; y++)
            for (int u = 0; u < n; u++) {
                t[y][u] = 0;
                for (int v = 0; v < n; v++) t[y][u] += k[y][v] * o[v * 8 + u] * c->mul[v * 8 + u];
            }
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                float v = 0;
                for (int u = 0; u < n; u++) v += k[x][u] * t[y][u];
                int b = lrintf(v * s) + 128;
                d[y * stride + x] = CLAMP(b, 0, 255);
            }
        return;
    }
    v4 a[8], b[8];  // the left and the right half
    __m128i z = _mm_setzero_si128();
    for (int y = 0; y < 8; y++) {
        __m128i s = _mm_loadu_si128((const __m128i *)(o + y * 8)), g = _mm_cmpgt_epi16(z, s);
        a[y] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(s, g)), _mm_loadu_ps(c->mul + y * 8));
        b[y] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpackhi_epi16(s, g)), _mm_loadu_ps(c->mul + y * 8 + 4));
    }
    turn8(a), turn8(b);
    _MM_TRANSPOSE4_PS(a[0], a[1], a[2], a[3]);
    _MM_TRANSPOSE4_PS(a[4], a[5], a[6], a[7]);
    _MM_TRANSPOSE4_PS(b[0], b[1], b[2], b[3]);
    _MM_TRANSPOSE4_PS(b[4], b[5], b[6], b[7]);
    v4 t[8] = { a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3] },
       w[8] = { a[4], a[5], a[6], a[7], b[4], b[5], b[6], b[7] };
    turn8(t), turn8(w);
    _MM_TRANSPOSE4_PS(t[0], t[1], t[2], t[3]);
    _MM_TRANSPOSE4_PS(t[4], t[5], t[6], t[7]);
    _MM_TRANSPOSE4_PS(w[0], w[1], w[2], w[3]);
    _MM_TRANSPOSE4_PS(w[4], w[5], w[6], w[7]);
    const __m128i mid = _mm_set1_epi16(128);
    for (int y = 0; y < 8; y++) {
        v4 l = y < 4 ? t[y] : w[y - 4], r = y < 4 ? t[y + 4] : w[y];
        __m128i s = _mm_add_epi16(_mm_packs_epi32(_mm_cvtps_epi32(l), _mm_cvtps_epi32(r)), mid);
        _mm_storel_epi64((__m128i *)(d + y * stride), _mm_packus_epi16(s, s));
    }
}

static void jpeg_restart(struct pixin *j) {
    j->buf = 0, j->bits = 0, j->eobrun = 0;
    for (int i = 0; i < j->nc; i++) j->c[i].pred = 0;
    if (j->mark >= 0xD0 && j->mark <= 0xD7) j->mark = 0;
    else if (!j->mark) {  // the marker is the next thing in the file, unless something is damaged
        const u8 *q = j->p;
        while (q + 1 < j->e && !(q[0] == 0xFF && q[1] >= 0xC0 && q[1] != 0xFF)) q++;
        if (q + 1 < j->e && q[1] >= 0xD0 && q[1] <= 0xD7) j->p = q + 2;
    }
    j->left = j->restart;
}

// ---- JPEG: the file
// -----------------------------------------------------------------------------------------------------
static void scan_all(struct pixin *j, struct comp **c, int n, int ss, int se, int ah, int al) {  // into the memory
    int across = j->mcu_w, lines = j->mcu_h;
    if (n == 1)  // only the blocks that are really seen
        across = ((j->w * c[0]->h + j->hmax - 1) / j->hmax + 7) >> 3,
        lines = ((j->h * c[0]->v + j->vmax - 1) / j->vmax + 7) >> 3;
    j->buf = 0, j->bits = 0, j->eobrun = 0, j->left = j->restart;
    for (int i = 0; i < j->nc; i++) j->c[i].pred = 0;
    for (int y = 0; y < lines; y++)
        for (int x = 0; x < across; x++) {
            if (j->restart && !j->left) jpeg_restart(j);
            for (int i = 0; i < n; i++) {
                int bx = n > 1 ? c[i]->h : 1, by = n > 1 ? c[i]->v : 1;
                for (int k = 0; k < bx * by; k++) {
                    size_t at = (size_t)(y * by + k / bx) * c[i]->bw + x * bx + k % bx;
                    short *o = c[i]->coef + at * c[i]->each;
                    if (j->prog) part(j, c[i], o, ss, se, ah, al);
                    else block(j, c[i], o);
                }
            }
            j->left--;
        }
}

static int be16(const u8 *p) { return p[0] << 8 | p[1]; }

static bool jpeg_open(struct pixin *j, int small) {
    static const float AAN[8] = { 1, 1.387039845f, 1.306562965f, 1.175875602f, 1, .785694958f, .541196100f,
        .275899379f };
    int prec = 8, seen = 0;
    bool frame = false;
    j->jpeg = true, j->adobe = -1, j->p += 2;
    for (;;) {
        int m = j->mark;
        j->mark = 0;
        if (!m) {
            while (j->p + 1 < j->e && !(j->p[0] == 0xFF && j->p[1] && j->p[1] != 0xFF)) j->p++;
            if (j->p + 1 >= j->e) break;
            m = j->p[1], j->p += 2;
        }
        if (m == 0xD9) break;
        if ((m >= 0xD0 && m <= 0xD8) || m == 1) continue;
        if (j->e - j->p < 2) break;
        int l = be16(j->p);
        const u8 *q = j->p + 2, *e = j->p + l;
        if (l < 2 || e > j->e) break;
        j->p = e;
        if (m == 0xDB)
            while (q < e) {
                int wide = *q >> 4, t = *q & 3;
                q++;
                if (e - q < (wide ? 128 : 64)) break;
                for (int i = 0; i < 64; i++) j->q[t][ZZ[i]] = wide ? be16(q + i * 2) : q[i];
                q += wide ? 128 : 64;
            }
        else if (m == 0xC4)
            while (e - q >= 17) {
                int t = *q & 3, ac = *q >> 4, n = 0;
                for (int i = 1; i <= 16; i++) n += q[i];
                if (n > 256 || e - q < 17 + n || !table(ac ? &j->ac[t] : &j->dc[t], q + 1, q + 17, n)) return false;
                q += 17 + n;
            }
        else if (m == 0xDD && l >= 4) j->restart = be16(q);
        else if (m == 0xEE && l >= 14 && !memcmp(q, "Adobe", 5)) j->adobe = q[11];
        else if (m >= 0xC0 && m <= 0xCF && m != 0xC8 && m != 0xCC) {
            if (m > 0xC2 || frame || l < 11) return false;  // arithmetic codes, pictures without loss
            frame = true, j->prog = m == 0xC2;
            prec = q[0], j->h = be16(q + 1), j->w = be16(q + 3), j->nc = q[5];
            if (prec != 8 || !j->w || !j->h || (j->nc != 1 && j->nc != 3 && j->nc != 4) || l < 8 + j->nc * 3)
                return false;
            j->hmax = j->vmax = 1;
            for (int i = 0; i < j->nc; i++) {
                struct comp *c = &j->c[i];
                c->id = q[6 + i * 3], c->h = q[7 + i * 3] >> 4, c->v = q[7 + i * 3] & 15, c->tq = q[8 + i * 3] & 3;
                if (!c->h || !c->v || c->h > 4 || c->v > 4) return false;
                if (j->nc == 1) c->h = c->v = 1;
                j->hmax = MAX(j->hmax, c->h), j->vmax = MAX(j->vmax, c->v);
            }
            for (int i = 0; i < j->nc; i++)
                if (j->hmax % j->c[i].h || j->vmax % j->c[i].v) return false;
            j->mcu_w = (j->w + 8 * j->hmax - 1) / (8 * j->hmax), j->mcu_h = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
        } else if (m == 0xDA) {
            if (!frame || l < 6) return false;
            int n = q[0];
            struct comp *in[4];
            if (n < 1 || n > j->nc || l < 6 + n * 2) return false;
            for (int i = 0; i < n; i++) {
                in[i] = NULL;
                for (int k = 0; k < j->nc; k++)
                    if (j->c[k].id == q[1 + i * 2]) in[i] = &j->c[k];
                if (!in[i]) in[i] = &j->c[i];
                in[i]->td = q[2 + i * 2] >> 4 & 3, in[i]->ta = q[2 + i * 2] & 3;
            }
            int ss = q[1 + n * 2], se = q[2 + n * 2], ah = q[3 + n * 2] >> 4, al = q[3 + n * 2] & 15;
            if (!seen++) {  // now everything about the picture is known
                for (j->down = 1; j->down < 8 && j->down * 2 <= small; j->down *= 2) {}
                for (int i = 0; i < j->nc; i++) {
                    struct comp *c = &j->c[i];
                    c->bw = j->mcu_w * c->h, c->bh = j->mcu_h * c->v;
                    c->n = 8 / j->down, c->hs = j->hmax / c->h, c->vs = j->vmax / c->v;
                    while (c->n < 8 && !(c->hs & 1) && !(c->vs & 1) && !(j->prog && j->down == 8))
                        c->n *= 2, c->hs /= 2, c->vs /= 2;  // colours are not made smaller than needed
                }
                if (j->prog || n < j->nc) {
                    j->stored = true;
                    size_t all = 0;
                    for (int i = 0; i < j->nc; i++)
                        j->c[i].each = j->prog && j->c[i].n == 1 ? 1 : 64,
                        all += (size_t)j->c[i].bw * j->c[i].bh * j->c[i].each * 2;
                    if (all > 1500u << 20) return false;
                    for (int i = 0; i < j->nc; i++)
                        if (!(j->c[i].coef = calloc((size_t)j->c[i].bw * j->c[i].bh, j->c[i].each * 2))) return false;
                }
            }
            if (!j->stored) break;  // the rows are read when they are wanted
            if (j->prog && (ss > 63 || se > 63 || se < ss || (ss && n > 1) || al > 13)) return false;
            if (!j->prog || !ss || in[0]->n > 1)
                scan_all(j, in, n, ss, se, ah, al);  // an eighth of the size needs no details
            if (!j->prog && seen >= j->nc) break;
        }
    }
    if (!frame || !seen) return false;
    for (int i = 0; i < j->nc; i++) {
        struct comp *c = &j->c[i];
        for (int k = 0; k < 64; k++) c->mul[k] = j->q[c->tq][k] * (c->n == 8 ? AAN[k >> 3] * AAN[k & 7] / 8 : 1);
        if (c->n < 8) c->mul[0] = j->q[c->tq][0];
        c->stride = c->bw * c->n;
        c->w = ((size_t)j->w * c->h * c->n + j->hmax * 8 - 1) / (j->hmax * 8),
        c->rows = ((size_t)j->h * c->v * c->n + j->vmax * 8 - 1) / (j->vmax * 8);
        c->px = malloc((size_t)c->stride * (c->v * c->n + 1) + 16);
        j->up[i] = malloc(j->mcu_w * j->hmax * (8 / j->down) + 32);
        if (!c->px || !j->up[i]) return false;
    }
    j->mute = j->adobe < 0;
    if (j->adobe < 0)
        j->adobe = j->nc == 3 && j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B' ? 0 : j->nc == 3;
    j->w = (j->w + j->down - 1) / j->down, j->h = (j->h + j->down - 1) / j->down;
    j->line = -1, j->unit = j->vmax * 8 / j->down;
    if (!j->stored) j->buf = 0, j->bits = 0, j->mark = 0, j->left = j->restart;
    return true;
}

static void blocks(struct pixin *j) {  // the next line of blocks
    short o[64];
    j->line++;
    for (int i = 0; i < j->nc; i++) {
        struct comp *c = &j->c[i];  // its last row is needed once more
        memcpy(c->px, c->px + (size_t)c->stride * c->v * c->n, c->stride);
    }
    for (int x = 0; x < j->mcu_w; x++) {
        if (!j->stored && j->restart && !j->left) jpeg_restart(j);
        for (int i = 0; i < j->nc; i++) {
            struct comp *c = &j->c[i];
            for (int v = 0; v < c->v; v++)
                for (int h = 0; h < c->h; h++) {
                    u8 *d = c->px + (size_t)c->stride * (1 + v * c->n) + (x * c->h + h) * c->n;
                    if (j->stored)
                        idct(c, c->coef + ((size_t)(j->line * c->v + v) * c->bw + x * c->h + h) * c->each, c->each > 1,
                            d, c->stride);
                    else {
                        int last = block(j, c, o);
                        idct(c, o, last, d, c->stride);
                    }
                }
        }
        j->left--;
    }
    if (!j->line)
        for (int i = 0; i < j->nc; i++) memcpy(j->c[i].px, j->c[i].px + j->c[i].stride, j->c[i].stride);
}

static const u8 *wide(
    struct pixin *j, int i, int y) {  // row y of the line of blocks (or -1) of one colour, as wide as the picture
    struct comp *c = &j->c[i];
    int near = y < 0 ? -1 : y / c->vs, w = c->w, rows = MIN(c->v * c->n, c->rows - j->line * c->v * c->n);
    const u8 *a = c->px + (size_t)c->stride * (near + 1);
    if (c->hs == 1 && c->vs == 1) return a;
    u8 *o = j->up[i];
    if (c->vs == 2) {  // between two rows: the nearer one counts three times
        int far = y < 0 ? 0 : y & 1 ? near + 1 : near - 1;
        if (far >= rows) far = near;
        if (far < 0 && !j->line) far = 0;
        const u8 *b = c->px + (size_t)c->stride * (far + 1);
        if (c->hs == 2) {
            int was = 3 * a[0] + b[0], now = was;
            for (int x = 0; x < w; x++) {
                int next = x + 1 < w ? 3 * a[x + 1] + b[x + 1] : now;
                o[2 * x] = (3 * now + was + 8) >> 4, o[2 * x + 1] = (3 * now + next + 7) >> 4;
                was = now, now = next;
            }
            return o;
        }
        for (int x = 0; x < w; x++)
            for (int k = 0; k < c->hs; k++) o[x * c->hs + k] = (3 * a[x] + b[x] + 2) >> 2;
        return o;
    }
    if (c->hs == 2) {
        for (int x = 0; x < w; x++)
            o[2 * x] = (3 * a[x] + a[MAX(x - 1, 0)] + 1) >> 2,
                  o[2 * x + 1] = (3 * a[x] + a[MIN(x + 1, w - 1)] + 2) >> 2;
        return o;
    }
    for (int x = 0; x < w; x++) memset(o + x * c->hs, a[x], c->hs);
    return o;
}

static void ycc(const u8 *y, const u8 *cb, const u8 *cr, u32 *o, int w) {
    const __m128i z = _mm_setzero_si128(), mid = _mm_set1_epi16(128), half = _mm_set1_epi16(8), a = _mm_set1_epi16(-1);
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        __m128i Y =
            _mm_add_epi16(_mm_slli_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(y + x)), z), 4), half);
        __m128i B =
            _mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(cb + x)), z), mid), 4);
        __m128i R =
            _mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(cr + x)), z), mid), 4);
        __m128i r = _mm_add_epi16(Y, _mm_add_epi16(R, _mm_mulhi_epi16(R, _mm_set1_epi16(26345))));
        __m128i g = _mm_sub_epi16(_mm_sub_epi16(Y, _mm_mulhi_epi16(B, _mm_set1_epi16(22554))),
            _mm_sub_epi16(R, _mm_mulhi_epi16(R, _mm_set1_epi16(18734))));
        __m128i b = _mm_add_epi16(Y, _mm_sub_epi16(_mm_slli_epi16(B, 1), _mm_mulhi_epi16(B, _mm_set1_epi16(14942))));
        r = _mm_packus_epi16(_mm_srai_epi16(r, 4), z), g = _mm_packus_epi16(_mm_srai_epi16(g, 4), z),
        b = _mm_packus_epi16(_mm_srai_epi16(b, 4), z);
        __m128i bg = _mm_unpacklo_epi8(b, g), ra = _mm_unpacklo_epi8(r, a);
        _mm_storeu_si128((__m128i *)(o + x), _mm_unpacklo_epi16(bg, ra));
        _mm_storeu_si128((__m128i *)(o + x + 4), _mm_unpackhi_epi16(bg, ra));
    }
    for (; x < w; x++) {
        int Y = y[x] << 16 | 32768, B = cb[x] - 128, R = cr[x] - 128;
        int r = (Y + 91881 * R) >> 16, g = (Y - 22554 * B - 46802 * R) >> 16, b = (Y + 116130 * B) >> 16;
        o[x] = 0xFF000000 | CLAMP(r, 0, 255) << 16 | CLAMP(g, 0, 255) << 8 | CLAMP(b, 0, 255);
    }
}

static bool jpeg_row(struct pixin *j, u32 *o) {
    // a row can want colours of the line of blocks below: the last row of a line waits for it
    int l = j->row / j->unit, y = j->row % j->unit;
    bool waits = y == j->unit - 1 && l + 1 < j->mcu_h;
    if (waits) l++, y = -1;
    while (j->line < l) {
        if (j->bad && !j->stored && j->line >= 0) j->bad = false;  // damaged: go on as well as possible
        blocks(j);
    }
    const u8 *c[4];
    int w = j->w;
    for (int i = 0; i < j->nc; i++) c[i] = wide(j, i, y);
    if (j->nc == 1)
        for (int x = 0; x < w; x++) o[x] = 0xFF000000 | c[0][x] * 0x10101u;
    else if (j->nc == 3 && !j->adobe)
        for (int x = 0; x < w; x++) o[x] = 0xFF000000 | c[0][x] << 16 | c[1][x] << 8 | c[2][x];
    else if (j->nc == 3) ycc(c[0], c[1], c[2], o, w);
    else {
        if (j->adobe == 2) ycc(c[0], c[1], c[2], o, w);
        for (int x = 0; x < w; x++) {  // printers' colours, written the other way round by everyone
            int r = c[0][x], g = c[1][x], b = c[2][x], k = c[3][x];
            if (j->adobe == 2) r = 255 - (o[x] >> 16 & 255), g = 255 - (o[x] >> 8 & 255), b = 255 - (o[x] & 255);
            o[x] = 0xFF000000 | (r * k + 127) / 255 << 16 | (g * k + 127) / 255 << 8 | (b * k + 127) / 255;
        }
    }
    return true;
}

// ---- PNG
// -----------------------------------------------------------------------------------------------------------------------
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool png_open(struct pixin *j) {
    j->p += 8;
    if (j->e - j->p < 33 || be32(j->p) != 13 || memcmp(j->p + 4, "IHDR", 4)) return false;
    const u8 *q = j->p + 8;
    j->w = be32(q), j->h = be32(q + 4), j->depth = q[8], j->kind = q[9];
    if (j->w < 1 || j->h < 1 || j->w > 1 << 20 || j->h > 1 << 20 || q[10] || q[11] || q[12])
        return false;  // interlaced ones need all of it
    static const u8 CH[7] = { 1, 0, 3, 1, 2, 0, 4 };
    if (j->kind > 6 || !(j->channels = CH[j->kind])) return false;
    if (j->depth != 8 && j->depth != 16 &&
        !((j->kind == 0 || j->kind == 3) && (j->depth == 1 || j->depth == 2 || j->depth == 4)))
        return false;
    if (j->kind == 3 && j->depth > 8) return false;
    j->bpp = MAX(1, j->channels * j->depth / 8), j->stride = ((size_t)j->w * j->channels * j->depth + 7) / 8;
    j->key[0] = -1;
    for (int i = 0; i < 256; i++) j->pal[i] = 0xFF000000;
    j->p += 25;
    while (j->e - j->p >= 12) {
        u32 l = be32(j->p);
        const u8 *b = j->p + 8;
        if (l > (size_t)(j->e - b)) l = j->e - b;  // cut off: as much as there is
        if (!memcmp(j->p + 4, "IDAT", 4)) {
            j->at = b, j->end = b + l;
            break;
        }
        if (!memcmp(j->p + 4, "PLTE", 4))
            for (u32 i = 0; i < l / 3 && i < 256; i++)
                j->pal[i] = 0xFF000000 | b[i * 3] << 16 | b[i * 3 + 1] << 8 | b[i * 3 + 2];
        if (!memcmp(j->p + 4, "tRNS", 4)) {
            if (j->kind == 3)
                for (u32 i = 0; i < l && i < 256; i++) j->pal[i] = premul((j->pal[i] & 0xFFFFFF) | (u32)b[i] << 24);
            else if (l >= 2u * j->channels && j->channels != 4)
                for (int i = 0; i < 3 && i < j->channels; i++) j->key[i] = be16(b + i * 2);
        }
        if ((size_t)(j->e - b) < l + 4) return false;
        j->p = b + l + 4;
    }
    if (!j->at) return false;
    j->now = calloc(1, j->stride + 1), j->was = calloc(1, j->stride + 1), j->dict = malloc(TINFL_LZ_DICT_SIZE),
    j->inf = malloc(sizeof(*j->inf));
    if (!j->now || !j->was || !j->dict || !j->inf) return false;
    tinfl_init(j->inf);
    j->st = TINFL_STATUS_NEEDS_MORE_INPUT;
    return true;
}

static size_t png_bytes(struct pixin *j, u8 *o, size_t n) {
    size_t got = 0;
    while (got < n) {
        if (j->from < j->to) {
            size_t k = MIN(n - got, j->to - j->from);
            memcpy(o + got, j->dict + j->from, k), got += k, j->from += k;
            continue;
        }
        if (j->st <= TINFL_STATUS_DONE) break;
        while (j->at == j->end && j->e - j->end >= 16 && !memcmp(j->end + 8, "IDAT", 4)) {  // the next part
            u32 l = be32(j->end + 4);
            j->at = j->end + 12, j->end = j->at + MIN((size_t)l, (size_t)(j->e - j->at));
        }
        if (j->to == TINFL_LZ_DICT_SIZE) j->from = j->to = 0;
        size_t in = j->end - j->at, out = TINFL_LZ_DICT_SIZE - j->to;
        j->st = tinfl_decompress(j->inf, j->at, &in, j->dict, j->dict + j->to, &out,
            TINFL_FLAG_PARSE_ZLIB_HEADER | (j->at < j->end ? TINFL_FLAG_HAS_MORE_INPUT : 0));
        j->at += in, j->to += out;
        if (!in && !out) break;
    }
    return got;
}

static bool png_row(struct pixin *j, u32 *o) {
    u8 *t = j->was;
    j->was = j->now, j->now = t;
    u8 *d = j->now, *u = j->was;
    size_t n = j->stride, bpp = j->bpp;
    if (png_bytes(j, d, n + 1) < n + 1) return false;
    int f = *d++;
    u++;
    if (f == 1)
        for (size_t i = bpp; i < n; i++) d[i] += d[i - bpp];
    else if (f == 2)
        for (size_t i = 0; i < n; i++) d[i] += u[i];
    else if (f == 3) {
        for (size_t i = 0; i < bpp && i < n; i++) d[i] += u[i] >> 1;
        for (size_t i = bpp; i < n; i++) d[i] += (d[i - bpp] + u[i]) >> 1;
    } else if (f == 4) {
        for (size_t i = 0; i < bpp && i < n; i++) d[i] += u[i];
        for (size_t i = bpp; i < n; i++) {
            int a = d[i - bpp], b = u[i], c = u[i - bpp], pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
            d[i] += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
    }
    int w = j->w, two = j->depth == 16 ? 2 : 1;
    if (j->kind == 3) {
        if (j->depth == 8)
            for (int x = 0; x < w; x++) o[x] = j->pal[d[x]];
        else
            for (int x = 0, m = (1 << j->depth) - 1; x < w; x++)
                o[x] = j->pal[d[x * j->depth >> 3] >> (8 - j->depth - (x * j->depth & 7)) & m];
    } else if (j->kind == 0) {
        for (int x = 0; x < w; x++) {
            int v, raw;
            if (j->depth < 8) {
                int m = (1 << j->depth) - 1;
                raw = d[x * j->depth >> 3] >> (8 - j->depth - (x * j->depth & 7)) & m, v = raw * 255 / m;
            } else v = d[x * two], raw = two == 2 ? be16(d + x * 2) : v;
            o[x] = raw == j->key[0] ? 0 : 0xFF000000 | v * 0x10101u;
        }
    } else if (j->kind == 4)
        for (int x = 0; x < w; x++) o[x] = premul((u32)d[(x * 2 + 1) * two] << 24 | d[x * 2 * two] * 0x10101u);
    else if (j->kind == 6)
        for (int x = 0; x < w; x++, d += 4 * two)
            o[x] = premul((u32)d[3 * two] << 24 | d[0] << 16 | d[two] << 8 | d[2 * two]);
    else
        for (int x = 0; x < w; x++, d += 3 * two) {
            o[x] = 0xFF000000 | d[0] << 16 | d[two] << 8 | d[2 * two];
            if (j->key[0] >= 0 &&
                (two == 2 ? be16(d) == j->key[0] && be16(d + 2) == j->key[1] && be16(d + 4) == j->key[2]
                          : d[0] == j->key[0] && d[1] == j->key[1] && d[2] == j->key[2]))
                o[x] = 0;
        }
    return true;
}

// ---- both
// --------------------------------------------------------------------------------------------------------------------------
void pixin_close(struct pixin *j) {
    if (!j) return;
    for (int i = 0; i < 4; i++) free(j->c[i].px), free(j->c[i].coef), free(j->up[i]);
    free(j->now), free(j->was), free(j->dict), free(j->inf), free(j->mix), free(j);
}

struct pixin *pixin_open(const void *data, size_t n, int small) {
    const u8 *d = data;
    struct pixin *j = calloc(1, sizeof(*j));
    if (!j) return NULL;
    j->p = d, j->e = d + n, j->turn = 1;
    bool ok = n > 4 && d[0] == 0xFF && d[1] == 0xD8 ? jpeg_open(j, small)
                                                    : n > 50 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8) && png_open(j);
    if (!ok) return pixin_close(j), NULL;
    if (j->jpeg) j->turn = exif_turn(d, n);
    return j;
}

bool pixin_row(struct pixin *j, u32 *row) {  // false: there are no more, or the file ends too early
    if (j->row >= j->h) return false;
    bool ok = j->jpeg ? jpeg_row(j, row) : png_row(j, row);
    j->row++;
    return ok;
}

int pixin_parts(const struct pixin *j) { return j->jpeg ? j->nc : 0; }

bool pixin_raw(
    struct pixin *j, u8 *o, int plain) {  // the numbers of a JPEG file; plain: 1 when no mark in the file says
    // that red, green and blue are mixed, they are not
    if (!j->jpeg || j->row >= j->h) return false;
    int l = j->row / j->unit, y = j->row % j->unit, n = j->nc, w = j->w;
    if (y == j->unit - 1 && l + 1 < j->mcu_h) l++, y = -1;
    while (j->line < l) {
        if (j->bad && !j->stored && j->line >= 0) j->bad = false;
        blocks(j);
    }
    const u8 *c[4];
    for (int i = 0; i < n; i++) c[i] = wide(j, i, y);
    j->row++;
    if (n == 1) return memcpy(o, c[0], w), true;
    if ((n == 3 && j->adobe && !(j->mute && plain == 1)) || (n == 4 && (j->adobe == 2 || (j->mute && plain == 0)))) {
        if (!j->mix && !(j->mix = malloc((w + 8) * sizeof(u32)))) return false;
        ycc(c[0], c[1], c[2], j->mix, w);
        if (n == 3)
            for (int x = 0; x < w; x++, o += 3) o[0] = j->mix[x] >> 16, o[1] = j->mix[x] >> 8, o[2] = j->mix[x];
        else
            for (int x = 0; x < w; x++, o += 4)
                o[0] = 255 - (j->mix[x] >> 16), o[1] = 255 - (j->mix[x] >> 8), o[2] = 255 - j->mix[x], o[3] = c[3][x];
        return true;
    }
    if (n == 3)
        for (int x = 0; x < w; x++, o += 3) o[0] = c[0][x], o[1] = c[1][x], o[2] = c[2][x];
    else
        for (int x = 0; x < w; x++, o += 4) o[0] = c[0][x], o[1] = c[1][x], o[2] = c[2][x], o[3] = c[3][x];
    return true;
}

int pixin_w(const struct pixin *j) { return j->w; }
int pixin_h(const struct pixin *j) { return j->h; }
int pixin_turn(const struct pixin *j) { return j->turn; }

static bool in_layers(const u8 *d, size_t n) {  // a progressive JPEG picture
    for (size_t i = 2; i + 4 < n && d[0] == 0xFF && d[i] == 0xFF && d[i + 1] != 0xDA; i += 2 + be16(d + i + 2))
        if (d[i + 1] == 0xC2) return true;
    return false;
}

struct image *image_decode_fit(const void *d, size_t n, int w, int h) {
    int iw, ih;
    if (!image_size(d, n, &iw, &ih) || w < 1 || h < 1) return NULL;
    float k = MIN(1, MIN((float)w / iw, (float)h / ih));
    int ow = MAX(1, lrintf(iw * k)), oh = MAX(1, lrintf(ih * k)), small = 1;
    // pictures in layers have to be in memory as a whole, unless an eighth of the size is nearly enough
    if ((float)iw * ih > 4e6f && iw >= 5.6f * ow && ih >= 5.6f * oh && in_layers(d, n)) small = 8;
    while (small < 8 && iw >= 2 * small * ow && ih >= 2 * small * oh) small *= 2;
    struct pixin *j = pixin_open(d, n, small);
    if (!j) {  // another kind of file: as a whole
        struct image *m = image_decode(d, n), *s = m && k < 1 ? image_scaled(m, ow, oh) : NULL;
        return s ? image_free(m), s : m;
    }
    if (j->turn > 4) {
        int t = ow;
        ow = oh, oh = t;
    }
    struct image *m = image_rows(j->w, j->h, ow, oh, (bool (*)(void *, u32 *))pixin_row, j);
    if (m && j->turn > 1) {
        struct image *t = image_turn(m, j->turn);
        if (t) image_free(m), m = t;
    }
    pixin_close(j);
    return m;
}

struct image *image_decode_most(const void *d, size_t n, float most, int *w, int *h) {
    int iw, ih;
    if (!image_size(d, n, &iw, &ih)) return NULL;
    if (w) *w = iw, *h = ih;
    float k = MIN(1, sqrtf(most / ((float)iw * ih)));
    return image_decode_fit(d, n, MAX(1, iw * k), MAX(1, ih * k));
}

const void *file_map(const char *path, size_t *n) {  // the file itself takes no memory of the program
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return NULL;
    void *p = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0
        ? mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0)
        : MAP_FAILED;
    close(fd);
    if (p == MAP_FAILED) return NULL;
    *n = st.st_size;
    return p;
}

void file_unmap(const void *p, size_t n) {
    if (p) munmap((void *)p, n);
}

struct image *image_load_fit(const char *path, int w, int h) {
    size_t n;
    const void *p = file_map(path, &n);
    struct image *m = p ? image_decode_fit(p, n, w, h) : NULL;
    file_unmap(p, n);
    return m;
}
