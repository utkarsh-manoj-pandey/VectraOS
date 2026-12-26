// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing: anti-aliased paths, rounded rectangles, shadows, images. Everything is software, SSE2 at most, so it runs on
// any x86-64.
#include "aura.h"
#include <emmintrin.h>
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PIC
#define STBI_NO_PSD
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "../../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "../../third_party/stb/stb_image_write.h"
#pragma GCC diagnostic pop

// ---- colours ------------------------------------------------------------------------------------
color mix(color a, color b, float t) {
    int k = (int)(clampf(t, 0, 1) * 256);
    u32 r = 0;
    for (int s = 0; s < 32; s += 8) {
        int x = a >> s & 255, y = b >> s & 255;
        r |= (u32)(x + ((y - x) * k >> 8)) << s;
    }
    return r;
}

float luma(color c) { return ((c >> 16 & 255) * 0.299f + (c >> 8 & 255) * 0.587f + (c & 255) * 0.114f) / 255; }
color on_color(color bg) { return luma(bg) > 0.62f ? RGB(0x10131A) : RGB(0xFFFFFF); }

color hsv(float h, float s, float v) {
    h = (h - floorf(h)) * 6;
    int i = (int)h;
    float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r[6] = { v, q, p, p, t, v }, g[6] = { t, v, v, q, p, p }, b[6] = { p, p, t, v, v, q };
    return 0xFF000000u | (u32)(r[i % 6] * 255 + .5f) << 16 | (u32)(g[i % 6] * 255 + .5f) << 8 |
        (u32)(b[i % 6] * 255 + .5f);
}

// ---- spans --------------------------------------------------------------------------------------
static inline __m128i mul255(__m128i a, __m128i b) {
    __m128i t = _mm_add_epi16(_mm_mullo_epi16(a, b), _mm_set1_epi16(128));
    return _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(t, 8)), 8);
}

static void span_solid(u32 *d, int n, u32 s) {  // premultiplied colour over n pixels
    u32 a = s >> 24;
    if (!a) return;
    if (a == 255) {
        while (n && ((uintptr_t)d & 15)) *d++ = s, n--;
        __m128i v = _mm_set1_epi32(s);
        for (; n >= 4; n -= 4, d += 4) _mm_store_si128((__m128i *)d, v);
        while (n--) *d++ = s;
        return;
    }
    __m128i zero = _mm_setzero_si128(), inv = _mm_set1_epi16(255 - a), v = _mm_set1_epi32(s);
    for (; n >= 4; n -= 4, d += 4) {
        __m128i x = _mm_loadu_si128((__m128i *)d), lo = mul255(_mm_unpacklo_epi8(x, zero), inv),
                hi = mul255(_mm_unpackhi_epi8(x, zero), inv);
        _mm_storeu_si128((__m128i *)d, _mm_add_epi8(_mm_packus_epi16(lo, hi), v));
    }
    while (n--) {
        *d = s + scale8(*d, 255 - a);
        d++;
    }
}

static void span_cov(u32 *d, const u8 *cov, int n, u32 s) {
    u32 a = s >> 24;
    for (int i = 0; i < n; i++) {
        u32 k = cov[i];
        if (!k) continue;
        if (k == 255 && a == 255) {
            d[i] = s;
            continue;
        }
        u32 c = k == 255 ? s : scale8(s, k);
        d[i] = c + scale8(d[i], 255 - (c >> 24));
    }
}

void span_over(u32 *d, const u32 *s, int n, int a) {
    __m128i zero = _mm_setzero_si128(), full = _mm_set1_epi16(255), al = _mm_set1_epi16(a),
            top = _mm_set1_epi32(0xFF000000);
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        __m128i x = _mm_loadu_si128((const __m128i *)s);
        if (a == 255) {
            int m = _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(x, top), top));
            if (m == 0xFFFF) {
                _mm_storeu_si128((__m128i *)d, x);
                continue;
            }
            if (_mm_movemask_epi8(_mm_cmpeq_epi32(x, zero)) == 0xFFFF) continue;
        }
        __m128i y = _mm_loadu_si128((__m128i *)d), sl = _mm_unpacklo_epi8(x, zero), sh = _mm_unpackhi_epi8(x, zero);
        if (a != 255) {
            sl = mul255(sl, al);
            sh = mul255(sh, al);
        }
        __m128i il = _mm_sub_epi16(full, _mm_shufflehi_epi16(_mm_shufflelo_epi16(sl, 0xFF), 0xFF)),
                ih = _mm_sub_epi16(full, _mm_shufflehi_epi16(_mm_shufflelo_epi16(sh, 0xFF), 0xFF));
        __m128i lo = _mm_add_epi16(sl, mul255(_mm_unpacklo_epi8(y, zero), il)),
                hi = _mm_add_epi16(sh, mul255(_mm_unpackhi_epi8(y, zero), ih));
        _mm_storeu_si128((__m128i *)d, _mm_packus_epi16(lo, hi));
    }
    for (; n > 0; n--, d++, s++) {
        u32 c = a == 255 ? *s : scale8(*s, a);
        *d = over(*d, c);
    }
}

// ---- canvas -------------------------------------------------------------------------------------
struct canvas canvas_for(u32 *px, int w, int h, int stride, float scale) {
    return (struct canvas){ px, w, h, stride, scale, 0, 0, { 0, 0, w, h }, NULL };
}

// web pages place things anywhere: sums of two such numbers still fit an int
static int px_at(float v) { return v > -1e8f ? v < 1e8f ? (int)floorf(v + 0.5f) : 100000000 : -100000000; }

struct box to_px(const struct canvas *c, struct rect r) {
    float x = (r.x + c->ox) * c->s, y = (r.y + c->oy) * c->s;
    return (struct box){ px_at(x), px_at(y), px_at(x + r.w * c->s), px_at(y + r.h * c->s) };
}

static struct box both(struct box a, struct box b) {
    return (struct box){ MAX(a.x0, b.x0), MAX(a.y0, b.y0), MIN(a.x1, b.x1), MIN(a.y1, b.y1) };
}

struct box clip_to(struct canvas *c, struct rect r) {
    struct box old = c->clip;
    c->clip = both(old, to_px(c, r));
    if (c->clip.x1 < c->clip.x0) c->clip.x1 = c->clip.x0;
    if (c->clip.y1 < c->clip.y0) c->clip.y1 = c->clip.y0;
    return old;
}

static void rr_path(struct rect r, float rad) {  // a rounded rectangle, added to the current path
    rad = MIN(rad, MIN(r.w, r.h) / 2);
    float a = (float)M_PI / 2;
    if (rad <= 0) {
        p_move(r.x, r.y);
        p_line(r.x + r.w, r.y);
        p_line(r.x + r.w, r.y + r.h);
        p_line(r.x, r.y + r.h);
        p_close();
        return;
    }
    p_move(r.x, r.y + rad);
    p_arc(r.x + rad, r.y + rad, rad, rad, 2 * a, 3 * a);
    p_arc(r.x + r.w - rad, r.y + rad, rad, rad, 3 * a, 4 * a);
    p_arc(r.x + r.w - rad, r.y + r.h - rad, rad, rad, 0, a);
    p_arc(r.x + rad, r.y + r.h - rad, rad, rad, a, 2 * a);
    p_close();
}

void clear(struct canvas *c, color col) {
    if (c->sink) {
        fill(c, R(-c->ox, -c->oy, c->w / c->s, c->h / c->s), col);
        return;
    }
    u32 v = premul(col);
    for (int y = c->clip.y0; y < c->clip.y1; y++) {
        u32 *d = c->px + (size_t)y * c->stride + c->clip.x0;
        int n = c->clip.x1 - c->clip.x0;
        if (v >> 24 == 255) span_solid(d, n, v);
        else
            for (int i = 0; i < n; i++) d[i] = v;
    }
}

void fill(struct canvas *c, struct rect r, color col) {
    if (c->sink) {
        p_begin(c);
        rr_path(r, 0);
        p_fill(col);
        return;
    }
    struct box b = both(to_px(c, r), c->clip);
    u32 v = premul(col);
    for (int y = b.y0; y < b.y1; y++)
        if (b.x1 > b.x0) span_solid(c->px + (size_t)y * c->stride + b.x0, b.x1 - b.x0, v);
}

// Coverage of a rounded rectangle at a pixel centre, from the distance to its edge.
static inline float rr_cov(float px, float py, struct box b, float r) {
    float cx = clampf(px, b.x0 + r, b.x1 - r), cy = clampf(py, b.y0 + r, b.y1 - r), dx = px - cx, dy = py - cy;
    if (dx == 0 || dy == 0) return 1;
    return clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0, 1);
}

static float rr_radius(const struct canvas *c, struct box b, float rad) {
    return MIN(rad * c->s, MIN(b.x1 - b.x0, b.y1 - b.y0) / 2.0f);
}

void round_grad(struct canvas *c, struct rect rc, float rad, color top, color bottom) {
    if (c->sink) {
        p_begin(c);
        rr_path(rc, rad);
        if (top == bottom) p_fill(top);
        else p_fill_grad(top, bottom, rc.x, rc.y, rc.x, rc.y + rc.h);
        return;
    }
    struct box b = to_px(c, rc), k = both(b, c->clip);
    if (k.x1 <= k.x0 || k.y1 <= k.y0) return;
    float r = rr_radius(c, b, rad);
    int ri = (int)ceilf(r);
    u32 flat = premul(top);
    bool same = top == bottom;
    for (int y = k.y0; y < k.y1; y++) {
        u32 v = same ? flat : premul(mix(top, bottom, (y - b.y0 + 0.5f) / (b.y1 - b.y0))),
            *d = c->px + (size_t)y * c->stride;
        bool corner = y < b.y0 + ri || y >= b.y1 - ri;
        int x0 = k.x0, x1 = k.x1;
        if (corner) {
            int l = MIN(b.x0 + ri, k.x1), e = MAX(b.x1 - ri, k.x0);
            for (int x = k.x0; x < l; x++) {
                float a = rr_cov(x + 0.5f, y + 0.5f, b, r);
                if (a > 0) {
                    u32 s = a >= 1 ? v : scale8(v, (u32)(a * 255 + 0.5f));
                    d[x] = over(d[x], s);
                }
            }
            for (int x = MAX(e, l); x < k.x1; x++) {
                float a = rr_cov(x + 0.5f, y + 0.5f, b, r);
                if (a > 0) {
                    u32 s = a >= 1 ? v : scale8(v, (u32)(a * 255 + 0.5f));
                    d[x] = over(d[x], s);
                }
            }
            x0 = MAX(l, k.x0);
            x1 = MIN(e, k.x1);
        }
        if (x1 > x0) span_solid(d + x0, x1 - x0, v);
    }
}

void round_fill(struct canvas *c, struct rect r, float rad, color col) {
    if (rad <= 0) fill(c, r, col);
    else round_grad(c, r, rad, col, col);
}

void round_line(struct canvas *c, struct rect rc, float rad, float width, color col) {
    if (c->sink) {
        p_begin(c);
        rr_path(rc, rad);
        rr_path(inset(rc, width), MAX(rad - width, 0));
        p_fill_eo(col);
        return;
    }
    struct box b = to_px(c, rc), k = both(b, c->clip);
    if (k.x1 <= k.x0 || k.y1 <= k.y0) return;
    float r = rr_radius(c, b, rad), w = MAX(1, roundf(width * c->s)), ri = MAX(r - w, 0);
    u32 v = premul(col);
    struct box in = { b.x0 + (int)w, b.y0 + (int)w, b.x1 - (int)w, b.y1 - (int)w };
    int edge = (int)ceilf(MAX(r, w));
    for (int y = k.y0; y < k.y1; y++) {
        u32 *d = c->px + (size_t)y * c->stride;
        bool mid = y >= b.y0 + edge && y < b.y1 - edge, flat = y < in.y0 || y >= in.y1;
        for (int x = k.x0; x < k.x1; x++) {
            // the empty middle
            if (x == b.x0 + edge && (mid || (!flat && true)) && b.x1 - edge > x) {
                int to = MIN(b.x1 - edge, k.x1);
                if (to > x) x = to;
                if (x >= k.x1) break;
            }
            if (flat && x >= b.x0 + edge && x < b.x1 - edge) {
                int to = MIN(b.x1 - edge, k.x1);
                span_solid(d + x, to - x, v);
                x = to - 1;
                continue;
            }
            float a = rr_cov(x + 0.5f, y + 0.5f, b, r);
            if (x >= in.x0 && x < in.x1 && y >= in.y0 && y < in.y1) a -= rr_cov(x + 0.5f, y + 0.5f, in, ri);
            if (a > 0.004f) {
                u32 s = a >= 1 ? v : scale8(v, (u32)(a * 255 + 0.5f));
                d[x] = over(d[x], s);
            }
        }
    }
}

// per thread: wallpapers and previews are drawn in the background
static _Thread_local float *tx;
static _Thread_local u8 *cov;
static _Thread_local int tx_cap, cov_cap;
static float gauss_int(float x) { return 0.5f + 0.5f * erff(x * 0.70710678f); }

void shadow(struct canvas *c, struct rect rc, float rad, float blur, float dy, color col) {
    if (c->sink) return;  // paper has no blur
    struct box hole = to_px(c, rc), b = to_px(c, R(rc.x, rc.y + dy, rc.w, rc.h));
    float sg = clampf(blur * c->s / 2, 0.5f, 1e6f);
    int m = (int)(sg * 3) + 1, w = b.x1 - b.x0, h = b.y1 - b.y0;
    struct box k = both((struct box){ b.x0 - m, b.y0 - m, b.x1 + m, b.y1 + m }, c->clip);
    if (k.x1 <= k.x0 || k.y1 <= k.y0) return;
    int n = k.x1 - k.x0;
    if (n > tx_cap) {
        tx_cap = n + 256;
        tx = realloc(tx, tx_cap * sizeof(*tx));
    }
    for (int x = k.x0; x < k.x1; x++) {
        float p = x + 0.5f - b.x0;
        tx[x - k.x0] = gauss_int(p / sg) - gauss_int((p - w) / sg);
    }
    float hr = rr_radius(c, hole, rad);
    int hi = (int)ceilf(hr);
    float a0 = (col >> 24);
    u32 rgb = col & 0xFFFFFF;
    if (hr > 0.3f * MIN(w, h) && w < 600) {  // round things: by distance, a product of two edges would look square
        for (int y = k.y0; y < k.y1; y++)
            for (int x = k.x0; x < k.x1; x++) {
                float qx = fabsf(x + 0.5f - (b.x0 + b.x1) / 2.0f) - w / 2.0f + hr,
                      qy = fabsf(y + 0.5f - (b.y0 + b.y1) / 2.0f) - h / 2.0f + hr,
                      sd = hypotf(MAX(qx, 0), MAX(qy, 0)) + MIN(MAX(qx, qy), 0) - hr;
                float a = gauss_int(-sd / sg) * a0;
                if (y >= hole.y0 && y < hole.y1 && x >= hole.x0 && x < hole.x1)
                    a *= 1 - rr_cov(x + 0.5f, y + 0.5f, hole, hr);
                if (a >= 0.5f) {
                    u32 *d = c->px + (size_t)y * c->stride + x;
                    *d = over(*d, premul(rgb | (u32)(a + 0.5f) << 24));
                }
            }
        return;
    }
    for (int y = k.y0; y < k.y1; y++) {
        float q = y + 0.5f - b.y0, ty = (gauss_int(q / sg) - gauss_int((q - h) / sg)) * a0;
        u32 *d = c->px + (size_t)y * c->stride;
        if (ty < 0.5f) continue;
        for (int x = k.x0; x < k.x1; x++) {
            float a = tx[x - k.x0] * ty;
            // under the object itself: nothing, except outside its round corners
            if (y >= hole.y0 && y < hole.y1 && x >= hole.x0 && x < hole.x1) {
                if (x == hole.x0 + hi || (y >= hole.y0 + hi && y < hole.y1 - hi)) {
                    int to = (y >= hole.y0 + hi && y < hole.y1 - hi) ? hole.x1 : hole.x1 - hi;
                    if (to > x) {
                        x = to - 1;
                        continue;
                    }
                }
                a *= 1 - rr_cov(x + 0.5f, y + 0.5f, hole, hr);
            }
            if (a >= 0.5f) d[x] = over(d[x], premul(rgb | (u32)(a + 0.5f) << 24));
        }
    }
}

// ---- paths: signed area coverage, accumulated per pixel -----------------------------------------
struct path {
    float *p;
    int n, cap;
    int *sub;
    int ns, cs;
    struct canvas *c;
    float x, y;
};

static _Thread_local struct path pt;

static void sub_new(void) {
    if (pt.ns + 1 >= pt.cs) {
        pt.cs = pt.cs * 2 + 16;
        pt.sub = realloc(pt.sub, pt.cs * sizeof(int));
    }
    pt.sub[pt.ns++] = pt.n;
}

static void add(float x, float y) {
    if (pt.n + 1 >= pt.cap) {
        pt.cap = pt.cap * 2 + 64;
        pt.p = realloc(pt.p, pt.cap * 2 * sizeof(float));
    }
    pt.p[pt.n * 2] = (x + pt.c->ox) * pt.c->s;
    pt.p[pt.n * 2 + 1] = (y + pt.c->oy) * pt.c->s;
    pt.n++;
    pt.x = x;
    pt.y = y;
}

void p_begin(struct canvas *c) {
    pt.n = pt.ns = 0;
    pt.c = c;
}

void p_move(float x, float y) {
    sub_new();
    add(x, y);
}

void p_line(float x, float y) { add(x, y); }

void p_close(void) {
    if (pt.ns && pt.n > pt.sub[pt.ns - 1]) {
        float *f = pt.p + pt.sub[pt.ns - 1] * 2;
        add(f[0] / pt.c->s - pt.c->ox, f[1] / pt.c->s - pt.c->oy);
    }
}

void p_cubic(float x1, float y1, float x2, float y2, float x, float y) {
    float x0 = pt.x, y0 = pt.y,
          len = (hypotf(x1 - x0, y1 - y0) + hypotf(x2 - x1, y2 - y1) + hypotf(x - x2, y - y2)) * pt.c->s;
    int n = (int)clampf(sqrtf(len) * 1.6f, 3, 96);
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, s = 1 - t, a = s * s * s, b = 3 * s * s * t, d = 3 * s * t * t, e = t * t * t;
        add(a * x0 + b * x1 + d * x2 + e * x, a * y0 + b * y1 + d * y2 + e * y);
    }
}

void p_quad(float x1, float y1, float x, float y) {
    float a = pt.x, b = pt.y;
    p_cubic(a + (x1 - a) * 2 / 3, b + (y1 - b) * 2 / 3, x + (x1 - x) * 2 / 3, y + (y1 - y) * 2 / 3, x, y);
}

void p_arc(float cx, float cy, float rx, float ry, float from, float to) {
    int n = (int)clampf(fabsf(to - from) * sqrtf(MAX(rx, ry) * pt.c->s) * 1.5f, 4, 200);
    for (int i = 0; i <= n; i++) {
        float a = from + (to - from) * i / n, x = cx + cosf(a) * rx, y = cy + sinf(a) * ry;
        if (i || !pt.ns || pt.n > pt.sub[pt.ns - 1]) add(x, y);
        else add(x, y);
    }
}

static _Thread_local float *acc;
static _Thread_local size_t acc_cap;

void draw_done(void) {
    free(tx);
    free(cov);
    free(pt.p);
    free(pt.sub);
    free(acc);
    tx = acc = NULL;
    cov = NULL;
    tx_cap = cov_cap = 0;
    acc_cap = 0;
    memset(&pt, 0, sizeof(pt));
}

static void edge(float *a, int w, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float dir = 1;
    if (y0 > y1) {
        float t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
        dir = -1;
    }
    if (y1 <= 0 || y0 >= h) return;
    float dxdy = (x1 - x0) / (y1 - y0), x = x0;
    if (y0 < 0) {
        x -= y0 * dxdy;
        y0 = 0;
    }
    int ye = MIN(h, (int)ceilf(y1));
    for (int y = (int)y0; y < ye; y++) {
        float *l = a + (size_t)y * (w + 2), dy = MIN(y + 1.0f, y1) - MAX((float)y, y0), xn = x + dxdy * dy,
              d = dy * dir;
        float xa = clampf(MIN(x, xn), 0, w), xb = clampf(MAX(x, xn), 0, w), fl = floorf(xa);
        int i0 = (int)fl, i1 = (int)ceilf(xb);
        x = xn;
        if (i1 <= i0 + 1) {
            float m = 0.5f * (xa + xb) - fl;
            l[i0] += d - d * m;
            l[i0 + 1] += d * m;
            continue;
        }
        float s = 1 / (xb - xa), f0 = xa - fl, a0 = 0.5f * s * (1 - f0) * (1 - f0), f1 = xb - i1 + 1,
              am = 0.5f * s * f1 * f1;
        l[i0] += d * a0;
        if (i1 == i0 + 2) l[i0 + 1] += d * (1 - a0 - am);
        else {
            float a1 = s * (1.5f - f0);
            l[i0 + 1] += d * (a1 - a0);
            for (int i = i0 + 2; i < i1 - 1; i++) l[i] += d * s;
            float a2 = a1 + (i1 - i0 - 3) * s;
            l[i1 - 1] += d * (1 - a2 - am);
        }
        l[i1] += d * am;
    }
}

struct paint {
    u32 a, b;
    bool grad;
    float x0, y0, dx, dy;
    bool evenodd;
};

static void flush_acc(struct canvas *c, struct box k, const struct paint *p) {
    int w = k.x1 - k.x0, h = k.y1 - k.y0;
    if (w > cov_cap) {
        cov_cap = w + 256;
        cov = realloc(cov, cov_cap);
    }
    for (int y = 0; y < h; y++) {
        float *l = acc + (size_t)y * (w + 2), s = 0;
        int first = -1, last = -1;
        for (int x = 0; x < w; x++) {
            s += l[x];
            float v = fabsf(s);
            if (p->evenodd) {
                v = fmodf(v, 2);
                if (v > 1) v = 2 - v;
            }
            int q = v >= 0.998f ? 255 : (int)(v * 255 + 0.5f);
            cov[x] = q;
            if (q) {
                if (first < 0) first = x;
                last = x;
            }
        }
        if (first < 0) continue;
        u32 *d = c->px + (size_t)(k.y0 + y) * c->stride + k.x0;
        if (!p->grad) {
            span_cov(d + first, cov + first, last - first + 1, p->a);
            continue;
        }
        for (int x = first; x <= last; x++)
            if (cov[x]) {
                float t = clampf((k.x0 + x + 0.5f - p->x0) * p->dx + (k.y0 + y + 0.5f - p->y0) * p->dy, 0, 1);
                u32 v = premul(mix(p->a, p->b, t));
                d[x] = over(d[x], cov[x] == 255 ? v : scale8(v, cov[x]));
            }
    }
}

enum { BAND = 128 };

static void poly_band(const float *p, int n, struct box k) {
    int w = k.x1 - k.x0, h = k.y1 - k.y0;
    for (int i = 0; i < n; i++) {
        int j = i + 1 < n ? i + 1 : 0;
        edge(acc, w, h, p[i * 2] - k.x0, p[i * 2 + 1] - k.y0, p[j * 2] - k.x0, p[j * 2 + 1] - k.y0);
    }
}

static bool acc_for(struct box k) {
    size_t n = (size_t)(k.x1 - k.x0 + 2) * (k.y1 - k.y0);
    if (n > acc_cap) {
        free(acc);
        acc_cap = n + 4096;
        acc = malloc(acc_cap * sizeof(float));
    }
    if (!acc) {
        acc_cap = 0;
        return false;
    }
    memset(acc, 0, n * sizeof(float));
    return true;
}

static struct box bounds(float grow) {
    float x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = 0; i < pt.n; i++) {
        float x = pt.p[i * 2], y = pt.p[i * 2 + 1];
        x0 = MIN(x0, x);
        x1 = MAX(x1, x);
        y0 = MIN(y0, y);
        y1 = MAX(y1, y);
    }
    x0 = clampf(x0, -1e6, 1e6);
    y0 = clampf(y0, -1e6, 1e6);
    x1 = clampf(x1, -1e6, 1e6);
    y1 = clampf(y1, -1e6, 1e6);
    return both(
        (struct box){ (int)floorf(x0 - grow), (int)floorf(y0 - grow), (int)ceilf(x1 + grow), (int)ceilf(y1 + grow) },
        pt.c->clip);
}

static void fill_path(const struct paint *p) {
    if (!pt.n || pt.c->sink) return;
    struct box b = bounds(0);
    for (int y = b.y0; y < b.y1; y += BAND) {
        struct box k = { b.x0, y, b.x1, MIN(b.y1, y + BAND) };
        if (k.x1 <= k.x0 || !acc_for(k)) return;
        for (int i = 0; i < pt.ns; i++) {
            int from = pt.sub[i], to = i + 1 < pt.ns ? pt.sub[i + 1] : pt.n;
            poly_band(pt.p + from * 2, to - from, k);
        }
        flush_acc(pt.c, k, p);
    }
}

void p_fill(color col) {
    if (pt.c->sink && pt.n) pt.c->sink->path(pt.c->sink, pt.c, pt.p, pt.n, pt.sub, pt.ns, col, col, NULL, false);
    fill_path(&(struct paint){ .a = premul(col) });
}

void p_fill_eo(color col) {
    if (pt.c->sink && pt.n) pt.c->sink->path(pt.c->sink, pt.c, pt.p, pt.n, pt.sub, pt.ns, col, col, NULL, true);
    fill_path(&(struct paint){ .a = premul(col), .evenodd = true });
}

static void fill_grad(color a, color b, float x0, float y0, float x1, float y1, bool eo) {
    struct canvas *c = pt.c;
    if (c->sink) {
        float g[4] = { (x0 + c->ox) * c->s, (y0 + c->oy) * c->s, (x1 + c->ox) * c->s, (y1 + c->oy) * c->s };
        if (pt.n) c->sink->path(c->sink, c, pt.p, pt.n, pt.sub, pt.ns, a, b, g, eo);
        return;
    }
    float dx = (x1 - x0) * c->s, dy = (y1 - y0) * c->s, l = dx * dx + dy * dy;
    if (l < 1e-6f) l = 1;
    fill_path(&(struct paint){ a, b, true, (x0 + c->ox) * c->s, (y0 + c->oy) * c->s, dx / l, dy / l, eo });
}

void p_fill_grad(color a, color b, float x0, float y0, float x1, float y1) { fill_grad(a, b, x0, y0, x1, y1, false); }
void p_fill_grad_eo(color a, color b, float x0, float y0, float x1, float y1) { fill_grad(a, b, x0, y0, x1, y1, true); }

static void quad_pos(float *q, int n) {
    float a = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        a += q[i * 2] * q[j * 2 + 1] - q[j * 2] * q[i * 2 + 1];
    }
    if (a < 0)
        for (int i = 0, j = n - 1; i < j; i++, j--)
            for (int k = 0; k < 2; k++) {
                float t = q[i * 2 + k];
                q[i * 2 + k] = q[j * 2 + k];
                q[j * 2 + k] = t;
            }
}

static void no_doubles(void) {  // the same point twice has no direction, which would look like a corner
    int n = 0;
    for (int i = 0; i < pt.ns; i++) {
        int from = pt.sub[i], to = i + 1 < pt.ns ? pt.sub[i + 1] : pt.n, start = n;
        for (int j = from; j < to; j++) {
            if (n > start && fabsf(pt.p[j * 2] - pt.p[n * 2 - 2]) + fabsf(pt.p[j * 2 + 1] - pt.p[n * 2 - 1]) < 2e-3f)
                continue;
            pt.p[n * 2] = pt.p[j * 2];
            pt.p[n * 2 + 1] = pt.p[j * 2 + 1];
            n++;
        }
        pt.sub[i] = start;
    }
    pt.n = n;
}

void p_stroke(float width, color col) {
    if (!pt.n) return;
    if (pt.c->sink) {
        pt.c->sink->stroke(pt.c->sink, pt.c, pt.p, pt.n, pt.sub, pt.ns, width * pt.c->s, col);
        return;
    }
    no_doubles();
    float r = MAX(width * pt.c->s, 0.7f) / 2;
    struct box b = bounds(r + 1);
    struct paint pa = { .a = premul(col) };
    int seg = (int)clampf(6 + r * 1.5f, 8, 40);
    for (int y = b.y0; y < b.y1; y += BAND) {
        struct box k = { b.x0, y, b.x1, MIN(b.y1, y + BAND) };
        if (k.x1 <= k.x0 || !acc_for(k)) return;
        for (int i = 0; i < pt.ns; i++) {
            int from = pt.sub[i], to = i + 1 < pt.ns ? pt.sub[i + 1] : pt.n;
            bool ring = to - from > 3 &&
                fabsf(pt.p[from * 2] - pt.p[to * 2 - 2]) + fabsf(pt.p[from * 2 + 1] - pt.p[to * 2 - 1]) < 4e-3f;
            for (int j = from; j < to; j++) {
                float x0 = pt.p[j * 2], y0 = pt.p[j * 2 + 1];
                if (y0 + r < k.y0 && (j + 1 >= to || pt.p[j * 2 + 3] + r < k.y0)) continue;
                if (y0 - r > k.y1 && (j + 1 >= to || pt.p[j * 2 + 3] - r > k.y1)) continue;
                bool joint = true;  // round caps and joins, left out where the line runs on nearly straight
                if (ring && j == to - 1) joint = false;
                else if ((j > from || ring) && j + 1 < to) {
                    int b4 = j > from ? j - 1 : to - 2;
                    float ax = x0 - pt.p[b4 * 2], ay = y0 - pt.p[b4 * 2 + 1], bx = pt.p[j * 2 + 2] - x0,
                          by = pt.p[j * 2 + 3] - y0, la = hypotf(ax, ay), lb = hypotf(bx, by);
                    if (la > 0 && lb > 0 && (ax * bx + ay * by) / (la * lb) > 0.985f) joint = r > 6;
                }
                if (joint) {
                    float q[80];
                    for (int s = 0; s < seg; s++) {
                        float a = s * 2 * (float)M_PI / seg;
                        q[s * 2] = x0 + cosf(a) * r;
                        q[s * 2 + 1] = y0 + sinf(a) * r;
                    }
                    poly_band(q, seg, k);
                }
                if (j + 1 < to) {
                    float x1 = pt.p[j * 2 + 2], y1 = pt.p[j * 2 + 3], dx = x1 - x0, dy = y1 - y0, l = hypotf(dx, dy);
                    if (l < 1e-4f) continue;
                    float nx = -dy / l * r, ny = dx / l * r;
                    float q[8] = { x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny };
                    quad_pos(q, 4);
                    poly_band(q, 4, k);
                }
            }
        }
        flush_acc(pt.c, k, &pa);
    }
}

void p_dash(float on, float off) {
    float s = pt.c->s;
    on *= s;
    off *= s;
    if (on <= 0 || off <= 0 || pt.n < 2) return;
    float *p = malloc(pt.n * 2 * sizeof(*p));
    int n = pt.n, ns = pt.ns, *sub = malloc(ns * sizeof(*sub));
    memcpy(p, pt.p, n * 2 * sizeof(*p));
    memcpy(sub, pt.sub, ns * sizeof(*sub));
    struct canvas *c = pt.c, flat = *c;
    flat.s = 1;
    flat.ox = flat.oy = 0;
    p_begin(&flat);
    for (int i = 0; i < ns; i++) {
        int e = i + 1 < ns ? sub[i + 1] : n;
        float left = on;
        bool pen = true;
        if (e > sub[i]) p_move(p[sub[i] * 2], p[sub[i] * 2 + 1]);
        for (int j = sub[i]; j + 1 < e && pt.n < 200000; j++) {
            float x = p[j * 2], y = p[j * 2 + 1], dx = p[j * 2 + 2] - x, dy = p[j * 2 + 3] - y, l = hypotf(dx, dy),
                  at = 0;
            if (l < 1e-6f) continue;
            while (l - at > left) {
                at += left;
                float px = x + dx * at / l, py = y + dy * at / l;
                if (pen) p_line(px, py);
                else p_move(px, py);
                pen = !pen;
                left = pen ? on : off;
                if (pt.n > 200000) break;
            }
            left -= l - at;
            if (pen) p_line(x + dx, y + dy);
        }
    }
    pt.c = c;
    free(p);
    free(sub);
}

void line(struct canvas *c, float x0, float y0, float x1, float y1, float width, color col) {
    p_begin(c);
    p_move(x0, y0);
    p_line(x1, y1);
    p_stroke(width, col);
}

void disc(struct canvas *c, float cx, float cy, float r, color col) {
    p_begin(c);
    sub_new();
    p_arc(cx, cy, r, r, 0, 2 * (float)M_PI);
    p_fill(col);
}

void arc(struct canvas *c, float cx, float cy, float r, float from, float to, float width, color col) {
    p_begin(c);
    sub_new();
    p_arc(cx, cy, r, r, from, to);
    p_stroke(width, col);
}

// two circles in opposite directions
void ring(struct canvas *c, float cx, float cy, float r, float width, color col) {
    p_begin(c);
    sub_new();
    p_arc(cx, cy, r + width / 2, r + width / 2, 0, 2 * (float)M_PI);
    sub_new();
    p_arc(cx, cy, r - width / 2, r - width / 2, 2 * (float)M_PI, 0);
    p_fill(col);
}

void squircle(struct canvas *c, struct rect r, float n, color a, color b) {
    p_begin(c);
    sub_new();
    int m = (int)clampf(r.w * c->s, 48, 160);
    for (int i = 0; i < m; i++) {
        float t = i * 2 * (float)M_PI / m, x = cosf(t), y = sinf(t);
        add(r.x + r.w / 2 + copysignf(powf(fabsf(x), 2 / n), x) * r.w / 2,
            r.y + r.h / 2 + copysignf(powf(fabsf(y), 2 / n), y) * r.h / 2);
    }
    p_fill_grad(a, b, r.x, r.y, r.x + r.w * 0.6f, r.y + r.h);
}

static float svg_num(const char **s) {
    const char *p = *s;
    while (*p == ' ' || *p == ',') p++;
    char *e;
    float v = strtof(p, &e);
    *s = e;
    return v;
}

static float svg_flag(const char **s) {
    const char *p = *s;
    while (*p == ' ' || *p == ',') p++;
    float v = *p == '1';
    if (*p) p++;
    *s = p;
    return v;
}

static void svg_arc(float x0, float y0, float rx, float ry, float rot, bool large, bool sweep, float x, float y,
    float ox, float oy, float k) {
    if (rx == 0 || ry == 0) {
        p_line(ox + x * k, oy + y * k);
        return;
    }
    float ph = rot * (float)M_PI / 180, cp = cosf(ph), sp = sinf(ph), dx = (x0 - x) / 2, dy = (y0 - y) / 2,
          x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
    rx = fabsf(rx);
    ry = fabsf(ry);
    float l = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (l > 1) {
        rx *= sqrtf(l);
        ry *= sqrtf(l);
    }
    float n = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1, d = rx * rx * y1 * y1 + ry * ry * x1 * x1,
          q = d > 0 ? sqrtf(MAX(n / d, 0)) : 0;
    if (large == sweep) q = -q;
    float cx1 = q * rx * y1 / ry, cy1 = -q * ry * x1 / rx, cx = cp * cx1 - sp * cy1 + (x0 + x) / 2,
          cy = sp * cx1 + cp * cy1 + (y0 + y) / 2;
    float a = atan2f((y1 - cy1) / ry, (x1 - cx1) / rx), b = atan2f((-y1 - cy1) / ry, (-x1 - cx1) / rx), da = b - a;
    if (sweep && da < 0) da += 2 * (float)M_PI;
    if (!sweep && da > 0) da -= 2 * (float)M_PI;
    int m = (int)clampf(fabsf(da) * sqrtf(MAX(rx, ry) * k * pt.c->s) * 1.6f, 3, 90);
    for (int i = 1; i <= m; i++) {
        float t = a + da * i / m, u = cosf(t) * rx, v = sinf(t) * ry;
        p_line(ox + (cp * u - sp * v + cx) * k, oy + (sp * u + cp * v + cy) * k);
    }
}

void p_svg(const char *d, float ox, float oy, float k) {
    float x = 0, y = 0, sx = 0, sy = 0, lx = 0, ly = 0;
    char cmd = 0, prev = 0;
    for (const char *s = d; *s;) {
        while (*s == ' ' || *s == ',' || *s == '\n') s++;
        if (!*s) break;
        if (isalpha((u8)*s)) cmd = *s++;
        else if (!cmd) break;
        bool rel = islower((u8)cmd);
        float bx = rel ? x : 0, by = rel ? y : 0;
        switch (toupper((u8)cmd)) {
        case 'M':
            x = bx + svg_num(&s);
            y = by + svg_num(&s);
            sx = x;
            sy = y;
            p_move(ox + x * k, oy + y * k);
            cmd = rel ? 'l' : 'L';
            break;
        case 'L':
            x = bx + svg_num(&s);
            y = by + svg_num(&s);
            p_line(ox + x * k, oy + y * k);
            break;
        case 'H':
            x = bx + svg_num(&s);
            p_line(ox + x * k, oy + y * k);
            break;
        case 'V':
            y = by + svg_num(&s);
            p_line(ox + x * k, oy + y * k);
            break;
        case 'C':
        case 'S': {
            float a, b;
            if (toupper((u8)cmd) == 'C') {
                a = bx + svg_num(&s);
                b = by + svg_num(&s);
            } else {
                bool c = strchr("CcSs", prev) && prev;
                a = c ? 2 * x - lx : x;
                b = c ? 2 * y - ly : y;
            }
            float c2 = bx + svg_num(&s), d2 = by + svg_num(&s), ex = bx + svg_num(&s), ey = by + svg_num(&s);
            p_cubic(ox + a * k, oy + b * k, ox + c2 * k, oy + d2 * k, ox + ex * k, oy + ey * k);
            lx = c2;
            ly = d2;
            x = ex;
            y = ey;
            break;
        }
        case 'Q':
        case 'T': {
            float a, b;
            if (toupper((u8)cmd) == 'Q') {
                a = bx + svg_num(&s);
                b = by + svg_num(&s);
            } else {
                bool c = strchr("QqTt", prev) && prev;
                a = c ? 2 * x - lx : x;
                b = c ? 2 * y - ly : y;
            }
            float ex = bx + svg_num(&s), ey = by + svg_num(&s);
            p_quad(ox + a * k, oy + b * k, ox + ex * k, oy + ey * k);
            lx = a;
            ly = b;
            x = ex;
            y = ey;
            break;
        }
        case 'A': {
            float rx = svg_num(&s), ry = svg_num(&s), ro = svg_num(&s), la = svg_flag(&s), sw = svg_flag(&s),
                  ex = bx + svg_num(&s), ey = by + svg_num(&s);
            svg_arc(x, y, rx, ry, ro, la, sw, ex, ey, ox, oy, k);
            x = ex;
            y = ey;
            break;
        }
        case 'Z':
            p_close();
            x = sx;
            y = sy;
            pt.x = ox + x * k;
            pt.y = oy + y * k;
            break;
        default: return;
        }
        prev = cmd;
    }
}

// ---- images -------------------------------------------------------------------------------------
struct image *image_new(int w, int h) {
    if (w < 1 || h < 1 || (long)w * h > 200000000L) return NULL;
    struct image *m = malloc(sizeof(*m));
    if (!m) return NULL;
    m->w = w;
    m->h = h;
    m->px = calloc((size_t)w * h, 4);
    if (!m->px) {
        free(m);
        return NULL;
    }
    return m;
}

void image_free(struct image *m) {
    if (m) {
        free(m->px);
        free(m);
    }
}

struct canvas image_canvas(struct image *m, float scale) { return canvas_for(m->px, m->w, m->h, m->w, scale); }

static struct image *from_rgba(u8 *p, int w, int h) {
    if (!p) return NULL;
    struct image *m = malloc(sizeof(*m));
    m->w = w;
    m->h = h;
    m->px = (u32 *)p;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
        u8 *q = p + i * 4;
        m->px[i] = premul((u32)q[3] << 24 | (u32)q[0] << 16 | (u32)q[1] << 8 | q[2]);
    }
    return m;
}

struct image *image_turn(const struct image *m, int o) {
    // a step to the right and down in the new picture is this far in the old one
    int w = m->w, h = m->h;
    struct image *t = o > 4 ? image_new(h, w) : image_new(w, h);
    if (!t) return NULL;
    long dx = 1, dy = w, at = 0, W = w, H = h;
    switch (o) {
    case 2:
        at = W - 1;
        dx = -1;
        dy = W;
        break;
    case 3:
        at = W * H - 1;
        dx = -1;
        dy = -W;
        break;
    case 4:
        at = W * (H - 1);
        dx = 1;
        dy = -W;
        break;
    case 5:
        dx = W;
        dy = 1;
        break;
    case 6:
        at = W * (H - 1);
        dx = -W;
        dy = 1;
        break;
    case 7:
        at = W * H - 1;
        dx = -W;
        dy = -1;
        break;
    case 8:
        at = W - 1;
        dx = W;
        dy = -1;
        break;
    }
    for (int y = 0; y < t->h; y++) {
        const u32 *q = m->px + at + dy * y;
        u32 *p = t->px + (size_t)y * t->w;
        for (int x = 0; x < t->w; x++) p[x] = q[dx * x];
    }
    return t;
}

// how the camera was held: the entry 0x112 in the first list of a photo's Exif part
static int exif_turn(const u8 *d, size_t n) {
    if (n < 20 || d[0] != 0xFF || d[1] != 0xD8) return 1;
    for (size_t i = 2; i + 4 < n && d[i] == 0xFF;) {
        u8 k = d[i + 1];
        size_t l = d[i + 2] << 8 | d[i + 3];
        if (k == 0xDA || l < 2 || i + 2 + l > n) return 1;
        const u8 *e = d + i + 4;
        size_t m = l - 2;
        i += 2 + l;
        if (k != 0xE1 || m < 20 || memcmp(e, "Exif\0", 6)) continue;
        e += 6;
        m -= 6;
        bool le = e[0] == 'I';
#define G2(p) (le ? (u32)e[p] | (u32)e[(p) + 1] << 8 : (u32)e[p] << 8 | (u32)e[(p) + 1])
        u32 at = le ? G2(4) | G2(6) << 16 : G2(4) << 16 | G2(6);
        if (at > m - 2) return 1;
        u32 c = G2(at);
        for (u32 q = 0; q < c && at + 2 + q * 12 + 12 <= m; q++)
            if (G2(at + 2 + q * 12) == 0x112) {
                u32 v = G2(at + 2 + q * 12 + 8);
                return v >= 1 && v <= 8 ? (int)v : 1;
            }
#undef G2
        return 1;
    }
    return 1;
}

struct image *image_decode(const void *d, size_t n) {
    int w, h, k;
    if (n > INT_MAX || !stbi_info_from_memory(d, n, &w, &h, &k) || (long)w * h > 100000000L) return NULL;
    struct image *m = from_rgba(stbi_load_from_memory(d, n, &w, &h, &k, 4), w, h);
    int o = m ? exif_turn(d, n) : 1;
    if (o > 1) {
        struct image *t = image_turn(m, o);
        if (t) {
            image_free(m);
            m = t;
        }
    }
    return m;
}

int image_decode_all(const void *d, size_t n, struct image ***out, int **ms) {
    int w, h, k, z = 0;
    *ms = NULL;
    u8 *p = n > INT_MAX ? NULL : stbi_load_gif_from_memory(d, n, ms, &w, &h, &z, &k, 4);
    if (!p) return 0;
    struct image **m = calloc(z, sizeof(*m));
    size_t l = (size_t)w * h * 4;
    int c = 0;
    for (; c < z; c++) {
        u8 *q = malloc(l);
        if (!q) break;
        memcpy(q, p + l * c, l);
        m[c] = from_rgba(q, w, h);
    }
    stbi_image_free(p);
    *out = m;
    return c;
}

struct image *image_load(const char *path) {
    size_t n;
    char *d = read_file(path, &n);
    if (!d) return NULL;
    struct image *m = image_decode(d, n);
    free(d);
    return m;
}

static void jpeg_part(void *x, void *data, int n) {
    struct {
        char *b;
        size_t n, cap;
    } *o = x;
    if (o->n + n > o->cap) o->b = realloc(o->b, o->cap = (o->n + n) * 2);
    memcpy(o->b + o->n, data, n);
    o->n += n;
}

void *image_jpeg(const struct image *m, int quality, size_t *n) {
    struct {
        char *b;
        size_t n, cap;
    } o = { 0 };
    size_t k = (size_t)m->w * m->h;
    u8 *q = malloc(k * 3);
    if (!q) return NULL;
    for (size_t i = 0; i < k; i++) {
        u32 v = m->px[i];
        q[i * 3] = v >> 16;
        q[i * 3 + 1] = v >> 8;
        q[i * 3 + 2] = v;
    }
    stbi_write_jpg_to_func(jpeg_part, &o, m->w, m->h, 3, q, quality);
    free(q);
    *n = o.n;
    return o.b;
}

int image_save_png(const struct image *m, const char *path) {
    u8 *q = malloc((size_t)m->w * m->h * 4);
    if (!q) return -1;
    for (size_t i = 0, n = (size_t)m->w * m->h; i < n; i++) {
        u32 v = m->px[i], a = v >> 24, k = a ? a : 1;
        q[i * 4] = MIN((v >> 16 & 255) * 255 / k, 255u);
        q[i * 4 + 1] = MIN((v >> 8 & 255) * 255 / k, 255u);
        q[i * 4 + 2] = MIN((v & 255) * 255 / k, 255u);
        q[i * 4 + 3] = a;
    }
    stbi_write_png_compression_level = 6;
    int ok = stbi_write_png(path, m->w, m->h, 4, q, m->w * 4);
    free(q);
    return ok ? 0 : -1;
}

// which source pixels make up each target pixel
static void weights(int from, int to, int **idx, float **wt, int *cnt) {
    float step = (float)from / to, half = MAX(step, 1.0f) / 2;
    int n = (int)ceilf(half * 2) + 2;
    *cnt = n;
    *idx = malloc(to * sizeof(int));
    *wt = calloc((size_t)to * n, sizeof(float));
    for (int i = 0; i < to; i++) {
        float mid = (i + 0.5f) * step, sum = 0;
        int a = (int)floorf(mid - half);
        (*idx)[i] = a;
        for (int j = 0; j < n; j++) {
            float p = a + j + 0.5f,
                  w = step > 1 ? MAX(0, MIN(p + 0.5f, mid + half) - MAX(p - 0.5f, mid - half))
                               : MAX(0, 1 - fabsf(p - mid));
            (*wt)[i * n + j] = w;
            sum += w;
        }
        for (int j = 0; j < n && sum > 0; j++) (*wt)[i * n + j] /= sum;
    }
}

struct image *image_scaled(const struct image *m, int w, int h) {
    struct image *o = image_new(w, h);
    if (!o || !m->w || !m->h) return o;
    int *ix, *iy, nx, ny;
    float *wx, *wy, *row = malloc((size_t)w * 4 * sizeof(float)), *tmp = malloc((size_t)w * 4 * sizeof(float));
    weights(m->w, w, &ix, &wx, &nx);
    weights(m->h, h, &iy, &wy, &ny);
    float **cache = calloc(ny, sizeof(*cache));
    int *have = malloc(ny * sizeof(int));
    for (int i = 0; i < ny; i++) {
        cache[i] = malloc((size_t)w * 4 * sizeof(float));
        have[i] = -1;
    }
    for (int y = 0; y < h; y++) {
        memset(row, 0, (size_t)w * 4 * sizeof(float));
        for (int j = 0; j < ny; j++) {
            float k = wy[y * ny + j];
            if (k == 0) continue;
            int sy = CLAMP(iy[y] + j, 0, m->h - 1), slot = sy % ny;
            float *l = cache[slot];
            if (have[slot] != sy) {  // scale this source row horizontally once
                have[slot] = sy;
                const u32 *s = m->px + (size_t)sy * m->w;
                for (int x = 0; x < w; x++) {
                    __m128 v = _mm_setzero_ps();
                    __m128i z = _mm_setzero_si128();
                    for (int i = 0; i < nx; i++) {
                        float q = wx[x * nx + i];
                        if (q == 0) continue;
                        __m128i p = _mm_cvtsi32_si128(s[CLAMP(ix[x] + i, 0, m->w - 1)]);
                        v = _mm_add_ps(v,
                            _mm_mul_ps(
                                _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(p, z), z)), _mm_set1_ps(q)));
                    }
                    _mm_storeu_ps(l + x * 4, v);
                }
            }
            __m128 kk = _mm_set1_ps(k);
            for (int x = 0; x < w * 4; x += 4)
                _mm_storeu_ps(row + x, _mm_add_ps(_mm_loadu_ps(row + x), _mm_mul_ps(_mm_loadu_ps(l + x), kk)));
        }
        u32 *d = o->px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            __m128i v = _mm_cvtps_epi32(_mm_loadu_ps(row + x * 4));
            v = _mm_packs_epi32(v, v);
            v = _mm_packus_epi16(v, v);
            d[x] = _mm_cvtsi128_si32(v);
        }
    }
    for (int i = 0; i < ny; i++) free(cache[i]);
    free(cache);
    free(have);
    free(ix);
    free(iy);
    free(wx);
    free(wy);
    free(row);
    free(tmp);
    return o;
}

static void box_line(const u32 *s, u32 *d, int n, int step, int r) {  // running average over 2r+1 pixels
    int a = 0, b = 0, c = 0, e = 0, k = 2 * r + 1;
    u32 m = ((1u << 24) + k / 2) / k;
#define ADD(v, o)                \
    do {                         \
        u32 q = (v);             \
        a o(int)(q >> 24);       \
        b o(int)(q >> 16 & 255); \
        c o(int)(q >> 8 & 255);  \
        e o(int)(q & 255);       \
    } while (0)
    for (int i = -r; i <= r; i++) ADD(s[(long)CLAMP(i, 0, n - 1) * step], +=);
    for (int i = 0; i < n; i++) {
        d[(long)i * step] = (u32)((u64)a * m >> 24) << 24 | (u32)((u64)b * m >> 24) << 16 |
            (u32)((u64)c * m >> 24) << 8 | (u32)((u64)e * m >> 24);
        ADD(s[(long)MIN(i + r + 1, n - 1) * step], +=);
        ADD(s[(long)MAX(i - r, 0) * step], -=);
    }
#undef ADD
}

void image_blur(struct image *m, int r) {
    if (r < 1 || !m) return;
    u32 *t = malloc((size_t)m->w * m->h * 4);
    if (!t) return;
    for (int pass = 0; pass < 3; pass++) {
        int q = MAX(1, (r + pass) / 2);
        for (int y = 0; y < m->h; y++) box_line(m->px + (size_t)y * m->w, t + (size_t)y * m->w, m->w, 1, q);
        for (int x = 0; x < m->w; x++) box_line(t + x, m->px + x, m->h, m->w, q);
    }
    free(t);
}

void blit(struct canvas *c, const u32 *px, int w, int h, int stride, int dx, int dy, int a) {
    if (c->sink) return;
    struct box k = both((struct box){ dx, dy, dx + w, dy + h }, c->clip);
    for (int y = k.y0; y < k.y1; y++)
        if (k.x1 > k.x0)
            span_over(
                c->px + (size_t)y * c->stride + k.x0, px + (size_t)(y - dy) * stride + (k.x0 - dx), k.x1 - k.x0, a);
}

void draw_image(struct canvas *c, const struct image *m, struct rect rc, float rad, float al) {
    if (!m) return;
    if (c->sink) {
        c->sink->picture(c->sink, c, m, R((rc.x + c->ox) * c->s, (rc.y + c->oy) * c->s, rc.w * c->s, rc.h * c->s), al);
        return;
    }
    struct box b = to_px(c, rc), k = both(b, c->clip);
    int w = b.x1 - b.x0, h = b.y1 - b.y0, a = (int)(clampf(al, 0, 1) * 255 + 0.5f);
    if (w < 1 || h < 1 || k.x1 <= k.x0 || k.y1 <= k.y0 || !a) return;
    // shrinking a lot: average
    struct image *t = NULL;
    if ((w * 2 < m->w || h * 2 < m->h) && (long)w * h < 4000000) {
        t = image_scaled(m, w, h);
        m = t ? t : m;
    }
    float r = rad > 0 ? rr_radius(c, b, rad) : 0;
    int ri = (int)ceilf(r);
    bool same = m->w == w && m->h == h;
    u32 *row = same ? NULL : malloc((size_t)(k.x1 - k.x0) * 4);
    for (int y = k.y0; y < k.y1; y++) {
        const u32 *s;
        int n = k.x1 - k.x0;
        if (same) s = m->px + (size_t)(y - b.y0) * m->w + (k.x0 - b.x0);
        else {
            int fy = (int)(((y - b.y0 + 0.5f) * m->h / h - 0.5f) * 256);
            fy = CLAMP(fy, 0, (m->h - 1) * 256);
            const u32 *l0 = m->px + (size_t)(fy >> 8) * m->w, *l1 = m->px + (size_t)MIN((fy >> 8) + 1, m->h - 1) * m->w;
            int ty = fy & 255;
            float st = (float)m->w / w * 256;
            for (int x = 0; x < n; x++) {
                int fx = (int)((k.x0 + x - b.x0 + 0.5f) * st - 128);
                fx = CLAMP(fx, 0, (m->w - 1) * 256);
                int i = fx >> 8, j = MIN(i + 1, m->w - 1), tx = fx & 255;
                u32 p = l0[i], q = l0[j], u = l1[i], v = l1[j];
#define L2(a, b, t)                                                               \
    ((((a) & 0xFF00FF) * (256 - (t)) + ((b) & 0xFF00FF) * (t)) >> 8 & 0xFF00FF) | \
        (((((a) >> 8) & 0xFF00FF) * (256 - (t)) + (((b) >> 8) & 0xFF00FF) * (t)) & 0xFF00FF00)
                u32 e = L2(p, q, tx), f = L2(u, v, tx);
                row[x] = L2(e, f, ty);
#undef L2
            }
            s = row;
        }
        u32 *d = c->px + (size_t)y * c->stride + k.x0;
        if (ri && (y < b.y0 + ri || y >= b.y1 - ri))
            for (int x = 0; x < n; x++) {
                float q = rr_cov(k.x0 + x + 0.5f, y + 0.5f, b, r);
                if (q > 0) d[x] = over(d[x], scale8(s[x], (u32)(q * a + 0.5f)));
            }
        else span_over(d, s, n, a);
    }
    free(row);
    image_free(t);
}

// ---- a turned view of a canvas ------------------------------------------------------------------
static struct canvas turn_flat(struct turn *t, struct canvas *c) {
    struct canvas k = *t->to;
    (void)c;
    k.s = 1;
    k.ox = k.oy = 0;
    return k;
}

static void turn_pts(const struct turn *t, const float *p, int n, const int *sub, int ns, struct canvas *flat) {
    p_begin(flat);
    for (int i = 0; i < ns; i++) {
        int e = i + 1 < ns ? sub[i + 1] : n;
        for (int j = sub[i]; j < e; j++) {
            float x = p[j * 2], y = p[j * 2 + 1], u = t->a * x + t->c * y + t->x, v = t->b * x + t->d * y + t->y;
            if (j == sub[i]) p_move(u, v);
            else p_line(u, v);
        }
    }
}

static void turn_path(struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int ns, color a, color b,
    const float *g, bool eo) {
    // the path that is being built stays as it is
    struct turn *t = (struct turn *)k;
    struct canvas f = turn_flat(t, c);
    struct path was = pt;
    memset(&pt, 0, sizeof(pt));
    turn_pts(t, p, n, sub, ns, &f);
    if (g)
        fill_grad(a, b, t->a * g[0] + t->c * g[1] + t->x, t->b * g[0] + t->d * g[1] + t->y,
            t->a * g[2] + t->c * g[3] + t->x, t->b * g[2] + t->d * g[3] + t->y, eo);
    else if (eo) p_fill_eo(a);
    else p_fill(a);
    free(pt.p);
    free(pt.sub);
    pt = was;
}

static void turn_stroke(
    struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int ns, float width, color col) {
    struct turn *t = (struct turn *)k;
    struct canvas f = turn_flat(t, c);
    struct path was = pt;
    memset(&pt, 0, sizeof(pt));
    turn_pts(t, p, n, sub, ns, &f);
    p_stroke(width, col);
    free(pt.p);
    free(pt.sub);
    pt = was;
}

static void turn_glyph(
    struct sink *k, struct canvas *c, int font, float size, float x, float base, int glyph, u32 cp, color col) {
    struct turn *t = (struct turn *)k;
    (void)cp;
    struct canvas g = *c;
    g.s = 1;
    g.ox = g.oy = 0;
    p_begin(&g);
    p_glyph(font, glyph, size, x, base);
    if (pt.n) turn_path(k, &g, pt.p, pt.n, pt.sub, pt.ns, col, col, NULL, false);
    (void)t;
}

static void turn_picture(struct sink *k, struct canvas *c, const struct image *m, struct rect r, float al) {
    struct turn *t = (struct turn *)k;
    float det = t->a * t->d - t->b * t->c;
    if (r.w < 0.5f || r.h < 0.5f || fabsf(det) < 1e-6f) return;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    (void)c;
    for (int i = 0; i < 4; i++) {
        float x = r.x + (i & 1 ? r.w : 0), y = r.y + (i & 2 ? r.h : 0), u = t->a * x + t->c * y + t->x,
              v = t->b * x + t->d * y + t->y;
        x0 = MIN(x0, u);
        x1 = MAX(x1, u);
        y0 = MIN(y0, v);
        y1 = MAX(y1, v);
    }
    if (t->to->sink) {  // a file wants a picture of its own, as sharp as the original
        float q = clampf(m->w / r.w, 0.25f, 4);
        if ((x1 - x0) * q * (y1 - y0) * q > 2e7f) q = sqrtf(2e7f / ((x1 - x0) * (y1 - y0)));
        struct image *o = image_new(ceilf((x1 - x0) * q), ceilf((y1 - y0) * q));
        if (!o) return;
        struct canvas oc = image_canvas(o, 1);
        struct turn z = *t;
        z.to = &oc;
        z.a *= q;
        z.b *= q;
        z.c *= q;
        z.d *= q;
        z.x = (z.x - x0) * q;
        z.y = (z.y - y0) * q;
        turn_picture(&z.k, c, m, r, 1);
        struct canvas f = turn_flat(t, c);
        draw_image(&f, o, R(x0, y0, x1 - x0, y1 - y0), 0, al);
        image_free(o);
        return;
    }
    struct image *small = NULL;
    float len = sqrtf(fabsf(det));
    if (r.w * len * 2 < m->w && r.w * len >= 1 && r.h * len >= 1 && r.w * len * r.h * len < 4e6f) {
        small = image_scaled(m, MAX(1, (int)(r.w * len)), MAX(1, (int)(r.h * len)));
        if (small) m = small;
    }
    struct canvas *to = t->to;
    struct box b = both((struct box){ px_at(x0) - 1, px_at(y0) - 1, px_at(x1) + 1, px_at(y1) + 1 }, to->clip);
    int a = (int)(clampf(al, 0, 1) * 255 + 0.5f);
    float ia = t->d / det, ib = -t->b / det, ic = -t->c / det, id = t->a / det, sx = m->w / r.w, sy = m->h / r.h;
    for (int y = b.y0; y < b.y1; y++)
        for (int x = b.x0; x < b.x1; x++) {
            float u = x + 0.5f - t->x, v = y + 0.5f - t->y, px = ia * u + ic * v - r.x, py = ib * u + id * v - r.y,
                  e = MIN(MIN(px, r.w - px), MIN(py, r.h - py)) * len + 0.5f;
            if (e <= 0) continue;
            float fx = clampf(px * sx - 0.5f, 0, m->w - 1), fy = clampf(py * sy - 0.5f, 0, m->h - 1);
            int ix = (int)fx, iy = (int)fy, jx = MIN(ix + 1, m->w - 1), jy = MIN(iy + 1, m->h - 1);
            u32 tx = (fx - ix) * 255, ty = (fy - iy) * 255;
            u32 p = scale8(m->px[(size_t)iy * m->w + ix], 255 - tx) + scale8(m->px[(size_t)iy * m->w + jx], tx),
                q = scale8(m->px[(size_t)jy * m->w + ix], 255 - tx) + scale8(m->px[(size_t)jy * m->w + jx], tx),
                s = scale8(p, 255 - ty) + scale8(q, ty);
            u32 *d = to->px + (size_t)y * to->stride + x;
            *d = over(*d, scale8(s, (u32)(MIN(e, 1) * a + 0.5f)));
        }
    image_free(small);
}

struct canvas turned(struct canvas *c, struct turn *t, struct rect r, float deg, bool mx, bool my) {
    float w = deg * (float)M_PI / 180, co = cosf(w), si = sinf(w), sx = mx ? -1 : 1, sy = my ? -1 : 1,
          x = (r.x + r.w / 2 + c->ox) * c->s, y = (r.y + r.h / 2 + c->oy) * c->s;
    *t = (struct turn){ .k = { turn_path, turn_stroke, turn_glyph, turn_picture },
        .to = c,
        .a = co * sx,
        .b = si * sx,
        .c = -si * sy,
        .d = co * sy };
    t->x = x - t->a * x - t->c * y;
    t->y = y - t->b * x - t->d * y;
    struct canvas k = *c;
    k.px = NULL;
    k.sink = &t->k;
    k.clip = (struct box){ -200000, -200000, 200000, 200000 };
    return k;
}
