// SPDX-License-Identifier: GPL-3.0-or-later
// What a window shows, as small as possible: strips of 32 rows, every row as a list of runs with up to 256 colours for
// each strip. A page of text takes a tenth of its pixels. Next to photos the rows are lists of runs and plain pixels,
// and where a photo fills the window, they are just pixels.
//
// The desktop reads this from memory that an app may change at any moment. That is why strip_row() trusts nothing it
// finds: every offset is checked when it is used, and every control byte is read exactly once.
#include "proto.h"
#include <emmintrin.h>

struct head {
    u32 row[STRIP];      // where a row begins, from the start of the strip: packed, or plain pixels
    u32 pal[STRIP / 4];  // where the colours of four rows are, 0: these rows are plain pixels, 1: mixed rows
};
// a packed row: 0..127: that many + 1 colour numbers follow; 128..191: n - 126 times the next colour; from 192 on: a
// long run, 66 + 14 bits, then its colour a mixed row, in words: 2 n: that many pixels follow; 2 n + 1: n times the
// next one

static inline void same(u32 *d, u32 v, int n) {
    __m128i k = _mm_set1_epi32((int)v);
    for (; n >= 4; n -= 4, d += 4) _mm_storeu_si128((__m128i *)d, k);
    while (n-- > 0) *d++ = v;
}

static inline int run_at(const u32 *p, int x, int w) {  // how many equal pixels follow
    int e = x + 1;
    u32 c = p[x];
    if (e < w && p[e] != c) return 1;
    __m128i k = _mm_set1_epi32((int)c);
    while (e + 4 <= w && _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_loadu_si128((const __m128i *)(p + e)), k)) == 0xFFFF)
        e += 4;
    while (e < w && p[e] == c) e++;
    return e - x;
}

static __thread struct {
    u32 key[1024], col[256];
    u16 at[1024];  // number of the colour + 1, 0: free
    int n;
} pal;

static void pal_clear(void) {
    memset(pal.at, 0, sizeof(pal.at));
    pal.n = 0;
}

static inline int pal_get(u32 c) {  // -1: too many colours
    u32 h = c * 0x9E3779B1u >> 22;
    for (; pal.at[h]; h = (h + 1) & 1023)
        if (pal.key[h] == c) return pal.at[h] - 1;
    if (pal.n == 256) return -1;
    pal.key[h] = c;
    pal.col[pal.n] = c;
    pal.at[h] = ++pal.n;
    return pal.n - 1;
}

static u8 *pack_row(const u32 *p, int w, u8 *o) {
    u8 *lit = NULL;  // the list of single colours that is being written
    for (int x = 0; x < w;) {
        int n = run_at(p, x, w), c = pal_get(p[x]);
        if (c < 0) return NULL;
        if (n < 3) {
            for (int i = 0; i < n; i++) {
                if (!lit || *lit == 127) {
                    lit = o++;
                    *lit = 0;
                } else ++*lit;
                *o++ = c;
            }
            x += n;
            continue;
        }
        lit = NULL;
        x += n;
        while (n) {
            int k = n < 66 ? n : MIN(n, 66 + 16383);
            if (n - k == 1) k--;  // a run has two pixels at least
            if (k < 66) *o++ = 126 + k;
            else {
                *o++ = 192 | (k - 66) >> 8;
                *o++ = (k - 66) & 255;
            }
            *o++ = c;
            n -= k;
        }
    }
    return o;
}

static u32 *mix_row(const u32 *p, int w, u32 *o) {
    u32 *lit = NULL;
    for (int x = 0; x < w;) {
        int n = run_at(p, x, w);
        if (n < 6) {
            if (!lit) {
                lit = o++;
                *lit = 0;
            }
            *lit += 2 * n;
            memcpy(o, p + x, n * 4);
            o += n;
        } else {
            lit = NULL;
            *o++ = 2 * n + 1;
            *o++ = p[x];
        }
        x += n;
    }
    return o;
}

size_t strip_room(int w) { return sizeof(struct head) + (size_t)STRIP * w * 5 + STRIP * 1040 + 64; }

size_t strip_pack(const u32 *px, int w, int rows, u8 *out) {
    struct head *h = (struct head *)out;
    u8 *o = out + sizeof(*h);
    int first = 0;  // of the groups that share these colours
    bool plain[STRIP / 4] = { 0 };
    memset(h, 0, sizeof(*h));
    pal_clear();
#define COLOURS(to)                                                \
    do { /* the groups from first to TO are done: their colours */ \
        o += -(uintptr_t)o & 3;                                    \
        for (int g_ = first; g_ < (to); g_++)                      \
            if (!plain[g_]) h->pal[g_] = o - out;                  \
        memcpy(o, pal.col, had * 4);                               \
        o += had * 4;                                              \
    } while (0)
    int had = 0;
    for (int g = 0; g * 4 < rows; g++) {
        u8 *start = o;
        int e = MIN(g * 4 + 4, rows);
        for (int y = g * 4; y < e; y++) {
            const u32 *p = px + (size_t)y * w;
            if (y && !memcmp(p, p - w, (size_t)w * 4) && !(y == g * 4 && (plain[g - 1] || first == g))) {
                h->row[y] = h->row[y - 1];
                continue;
            }
            h->row[y] = o - out;
            u8 *q = pack_row(p, w, o);
            if (q && q - start < (y - g * 4 + 1) * w * 4) {
                o = q;
                continue;
            }
            o = start;
            if (first < g) {  // once more with colours of its own
                COLOURS(g);
                first = g;
                start = o;
                pal_clear();
                y = g * 4 - 1;
                had = 0;
                continue;
            }
            plain[g] = true;
            first = g + 1;
            pal_clear();
            o += -(uintptr_t)o & 3;
            start = o;
            size_t all = (size_t)(e - g * 4) * w * 4;
            for (int k = g * 4; k < e; k++) {
                const u32 *r = px + (size_t)k * w;
                if (k > g * 4 && !memcmp(r, r - w, (size_t)w * 4)) h->row[k] = h->row[k - 1];
                else {
                    h->row[k] = o - out;
                    o = (u8 *)mix_row(r, w, (u32 *)o);
                }
            }
            h->pal[g] = 1;
            if ((size_t)(o - start) < all) break;
            h->pal[g] = 0;
            memcpy(start, px + (size_t)g * 4 * w, all);
            for (int k = g * 4; k < e; k++) h->row[k] = start - out + (size_t)(k - g * 4) * w * 4;
            o = start + all;
            break;
        }
        had = pal.n;
    }
    COLOURS((rows + 3) / 4);
#undef COLOURS
    return o - out;
}

static const u32 *nothing(u32 *d, int n) {
    memset(d, 0, (size_t)n * 4);
    return d;
}

// n pixels of row y of a strip from x on: in the memory itself or in d
const u32 *strip_row(const u8 *mem, size_t size, struct strip s, int w, int y, int x, int n, u32 *d) {
    if (n <= 0 || y < 0 || y >= STRIP || x < 0 || x + n > w || s.off & 15 || size < sizeof(struct head) ||
        s.off > size - sizeof(struct head))
        return nothing(d, MAX(n, 0));
    const volatile struct head *h = (const volatile struct head *)(mem + s.off);
    size_t at = (size_t)s.off + h->row[y], cols = h->pal[y / 4];
    if (!cols) {
        if (at & 3 || at > size || size - at < (size_t)w * 4) return nothing(d, n);
        return (const u32 *)(mem + at) + x;
    }
    const u32 *start = d;
    if (cols == 1) {
        if (at & 3) return nothing(d, n);
        while (n > 0 && at < size && size - at >= 8) {
            u32 t = *(const volatile u32 *)(mem + at), k = t >> 1;
            at += 4;
            const u32 *p = (const u32 *)(mem + at);
            if (!(t & 1) && k > (size - at) / 4) break;
            at += t & 1 ? 4 : (size_t)k * 4;
            if ((u32)x >= k) {
                x -= k;
                continue;
            }
            k = MIN(k - x, (u32)n);
            if (t & 1) same(d, *p, k);
            else memcpy(d, p + x, (size_t)k * 4);
            x = 0;
            n -= k;
            d += k;
        }
        if (n > 0) nothing(d, n);
        return start;
    }
    cols += s.off;
    static u32 spare[256];
    const u32 *c = (const u32 *)(mem + cols);
    if (cols & 3 || cols >= size) return nothing(d, n);
    if (size - cols < sizeof(spare)) {
        memset(spare, 0, sizeof(spare));
        memcpy(spare, c, (size - cols) & ~3ul);
        c = spare;
    }
    size_t p = at;
    while (n > 0) {
        if (p >= size) break;
        int t = *(const volatile u8 *)(mem + p++);
        if (t < 128) {
            int k = t + 1;
            if (size - p < (size_t)k) break;
            const u8 *q = mem + p;
            p += k;
            if (x >= k) {
                x -= k;
                continue;
            }
            q += x;
            k = MIN(k - x, n);
            x = 0;
            n -= k;
            for (; k > 0; k--) *d++ = c[*q++];
            continue;
        }
        int k = t - 126;
        if (t >= 192) {
            if (p >= size) break;
            k = ((t & 63) << 8 | *(const volatile u8 *)(mem + p++)) + 66;
        }
        if (p >= size) break;
        u32 v = c[mem[p++]];
        if (x >= k) {
            x -= k;
            continue;
        }
        k = MIN(k - x, n);
        x = 0;
        n -= k;
        same(d, v, k);
        d += k;
    }
    if (n > 0) nothing(d, n);
    return start;
}
