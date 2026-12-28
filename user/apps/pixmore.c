// SPDX-License-Identifier: GPL-3.0-or-later
// Further kinds of picture files: WebP (with Google's libwebp), TIFF, Windows icons, QOI; drawings (SVG, WMF, EMF) are
// painted. The toolkit asks here for every file that it does not know itself, see image_more in aura.h.
#include "pix.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "webp/decode.h"
#include "webp/demux.h"

bool meta_more(const void *data, size_t n, int *w, int *h, struct image **m);  // meta.c
bool svg_more(const void *data, size_t n, int *w, int *h, struct image **m);   // web_svg.c
size_t fax_bitmap(const u8 *p, size_t n, u8 *out, int w, int h, int stride);   // fax.c

enum { MOST = 100000000 };

// ---- WebP
// ---------------------------------------------------------------------------------------------------------------
int webp_all(const void *d, size_t n, struct image ***out, int **ms, float most) {  // the pictures of an animation
    WebPAnimDecoderOptions o;
    WebPData w = { d, n };
    WebPAnimInfo i;
    if (!WebPAnimDecoderOptionsInit(&o)) return 0;
    o.color_mode = MODE_bgrA;
    WebPAnimDecoder *a = WebPAnimDecoderNew(&w, &o);
    if (!a) return 0;
    int c = 0, was = 0, t;
    if (WebPAnimDecoderGetInfo(a, &i) && (double)i.canvas_width * i.canvas_height < MOST) {
        int most_n = MIN((double)i.frame_count, MAX(1, most / ((double)i.canvas_width * i.canvas_height)));
        *out = calloc(most_n, sizeof(**out)), *ms = calloc(most_n, sizeof(**ms));
        u8 *b;
        while (c < most_n && WebPAnimDecoderGetNext(a, &b, &t)) {
            struct image *m = image_new(i.canvas_width, i.canvas_height);
            if (!m) break;
            memcpy(m->px, b, (size_t)m->w * m->h * 4);
            (*ms)[c] = t - was, was = t, (*out)[c++] = m;
        }
        if (!c) free(*out), free(*ms), *out = NULL, *ms = NULL;
    }
    WebPAnimDecoderDelete(a);
    return c;
}

static bool webp(const u8 *d, size_t n, int *w, int *h, struct image **m) {
    WebPDecoderConfig c;
    if (!WebPInitDecoderConfig(&c) || WebPGetFeatures(d, n, &c.input) != VP8_STATUS_OK) return false;
    *w = c.input.width, *h = c.input.height;
    if (!m) return true;
    if (c.input.has_animation) {
        struct image **all = NULL;
        int *ms = NULL;
        if (webp_all(d, n, &all, &ms, 1)) *m = all[0];
        free(all), free(ms);
        return *m;
    }
    if ((double)*w * *h > 40e6) {
        float f = sqrtf(40e6f / ((float)*w * *h));
        c.options.use_scaling = 1, c.options.scaled_width = *w * f, c.options.scaled_height = *h * f;
    }
    int W = c.options.use_scaling ? c.options.scaled_width : *w,
        H = c.options.use_scaling ? c.options.scaled_height : *h;
    if (!(*m = image_new(W, H))) return false;
    c.output.colorspace = MODE_bgrA, c.output.is_external_memory = 1;
    c.output.u.RGBA = (WebPRGBABuffer){ (u8 *)(*m)->px, W * 4, (size_t)W * H * 4 };
    int r = WebPDecode(d, n, &c);
    WebPFreeDecBuffer(&c.output);
    if (r != VP8_STATUS_OK && r != VP8_STATUS_NOT_ENOUGH_DATA) return image_free(*m), *m = NULL, false;
    if (!c.input.has_alpha)
        for (size_t i = 0; i < (size_t)W * H; i++) (*m)->px[i] |= 0xFF000000;
    return true;
}

// ---- QOI
// ----------------------------------------------------------------------------------------------------------------
static u32 b32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool qoi(const u8 *d, size_t n, int *w, int *h, struct image **m) {
    if (n < 22 || memcmp(d, "qoif", 4)) return false;
    u32 W = b32(d + 4), H = b32(d + 8);
    if (!W || !H || W > 60000 || H > 60000 || (double)W * H > MOST) return false;
    *w = W, *h = H;
    if (!m) return true;
    if (!(*m = image_new(W, H))) return false;
    u32 seen[64] = { 0 }, c = 0xFF000000;  // A R G B
    const u8 *p = d + 14, *e = d + n;
    int run = 0;
    for (size_t i = 0; i < (size_t)W * H; i++) {
        if (run) run--;
        else if (p < e) {
            u8 b = *p++;
            u32 r = c >> 16 & 255, g = c >> 8 & 255, bl = c & 255, a = c >> 24;
            if (b == 0xFE && e - p >= 3) r = p[0], g = p[1], bl = p[2], p += 3;
            else if (b == 0xFF && e - p >= 4) r = p[0], g = p[1], bl = p[2], a = p[3], p += 4;
            else if (b < 64) c = seen[b], r = c >> 16 & 255, g = c >> 8 & 255, bl = c & 255, a = c >> 24;
            else if (b < 128) r += (b >> 4 & 3) - 2, g += (b >> 2 & 3) - 2, bl += (b & 3) - 2;
            else if (b < 192 && p < e) {
                int dg = (b & 63) - 32;
                r += dg + (*p >> 4) - 8, g += dg, bl += dg + (*p & 15) - 8, p++;
            } else run = b & 63;
            r &= 255, g &= 255, bl &= 255;
            c = a << 24 | r << 16 | g << 8 | bl;
            seen[(r * 3 + g * 5 + bl * 7 + a * 11) & 63] = c;
        }
        (*m)->px[i] = premul(c);
    }
    return true;
}

// ---- Windows icons and cursors
// --------------------------------------------------------------------------------------------
static u32 l16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 l32(const u8 *p) { return l16(p) | l16(p + 2) << 16; }

static bool ico(const u8 *d, size_t n, int *w, int *h, struct image **m) {
    if (n < 22 || l16(d) || (l16(d + 2) != 1 && l16(d + 2) != 2)) return false;
    int c = l16(d + 4), best = -1;
    long most = 0;
    if (!c || c > 256 || n < 6 + 16 * (size_t)c) return false;
    for (int i = 0; i < c; i++) {  // the largest one with the most colours
        const u8 *e = d + 6 + i * 16;
        u32 at = l32(e + 12), size = l32(e + 8);
        if (size < 40 || at > n || size > n - at || e[3]) continue;
        long v = (long)(e[0] ? e[0] : 256) * (e[1] ? e[1] : 256) * 64 + (l16(d + 2) == 1 ? MIN(l16(e + 6), 32u) : 0);
        if (v > most) most = v, best = i;
    }
    if (best < 0) return false;
    const u8 *b = d + l32(d + 6 + best * 16 + 12), *e = b + l32(d + 6 + best * 16 + 8);
    if (!memcmp(b, "\x89PNG", 4)) {
        if (!image_size(b, e - b, w, h)) return false;
        return !m || (*m = image_decode(b, e - b));
    }
    int W = l32(b + 4), H = l32(b + 8) / 2, bits = l16(b + 14), used = l32(b + 32);
    if (l32(b) != 40 || W < 1 || H < 1 || W > 1024 || H > 1024 || l32(b + 16) ||
        (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32))
        return false;
    if (bits <= 8 && (used <= 0 || used > 1 << bits)) used = 1 << bits;
    if (bits > 8) used = 0;
    const u8 *pal = b + 40, *px = pal + used * 4;
    size_t row = (size_t)(W * bits + 31) / 32 * 4, mrow = (size_t)(W + 31) / 32 * 4;
    if (px + row * H > e) return false;
    const u8 *mask = px + row * H + mrow * H <= e ? px + row * H : NULL;
    *w = W, *h = H;
    if (!m) return true;
    if (!(*m = image_new(W, H))) return false;
    bool any = false;  // old icons with 32 bits say nothing there
    for (int y = 0; bits == 32 && y < H; y++)
        for (int x = 0; x < W; x++) any |= px[row * y + x * 4 + 3] != 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const u8 *q = px + row * (H - 1 - y);
            u32 v;
            if (bits == 32) v = l32(q + x * 4) | (any ? 0 : 0xFF000000);
            else if (bits == 24) v = 0xFF000000 | q[x * 3 + 2] << 16 | q[x * 3 + 1] << 8 | q[x * 3];
            else {
                int i = bits == 8 ? q[x] : bits == 4 ? q[x / 2] >> (x & 1 ? 0 : 4) & 15 : q[x / 8] >> (7 - (x & 7)) & 1;
                v = 0xFF000000 | (i < used ? l32(pal + i * 4) & 0xFFFFFF : 0);
            }
            if (mask && !any && mask[mrow * (H - 1 - y) + x / 8] >> (7 - (x & 7)) & 1) v = 0;
            (*m)->px[(size_t)y * W + x] = premul(v);
        }
    return true;
}

// ---- TIFF
// ---------------------------------------------------------------------------------------------------------------
struct tif {
    const u8 *d;
    size_t n;
    bool be;
    const u8 *tag[600];
    // what the tags say
    int w, h, bits, comp, photo, spp, rows, planar, pred, extra, turn, tw, th, fmt, fill;
    const u8 *map;  // colours of a palette: 16 bits each
};

static u32 t16(const struct tif *t, const u8 *p) { return t->be ? (u32)(p[0] << 8 | p[1]) : l16(p); }
static u32 t32(const struct tif *t, const u8 *p) { return t->be ? b32(p) : l32(p); }

static u32 val(const struct tif *t, int tag, u32 i, u32 no) {
    const u8 *e = tag >= 200 && tag < 600 ? t->tag[tag] : NULL;
    if (!e || i >= t32(t, e + 4)) return no;
    int k = t16(t, e + 2), z = k == 3 || k == 8 ? 2 : k == 1 || k == 2 || k == 6 || k == 7 ? 1 : 4;
    size_t all = (size_t)t32(t, e + 4) * z;
    const u8 *p = e + 8;
    if (all > 4) {
        u32 at = t32(t, p);
        if (at > t->n || all > t->n - at) return no;
        p = t->d + at;
    }
    p += (size_t)i * z;
    return z == 1 ? *p : z == 2 ? t16(t, p) : t32(t, p);
}

static const u8 *bytes(const struct tif *t, int tag, size_t *n) {
    const u8 *e = t->tag[tag];
    if (!e) return NULL;
    int k = t16(t, e + 2);
    *n = (size_t)t32(t, e + 4) * (k == 3 ? 2 : 1);
    u32 at = t32(t, e + 8);
    if (*n <= 4) return e + 8;
    return at <= t->n && *n <= t->n - at ? t->d + at : NULL;
}

static size_t lzw(const u8 *p, size_t n, u8 *o, size_t max) {
    static __thread u16 pre[4097];
    static __thread u8 ch[4097], st[4200];
    u32 acc = 0;
    int nb = 0, w = 9, next = 258, last = -1;
    size_t k = 0;
    u8 first = 0;
    for (size_t i = 0; k < max;) {
        while (nb < w && i < n) acc = acc << 8 | p[i++], nb += 8;
        if (nb < w) break;
        int c = acc >> (nb - w) & ((1 << w) - 1);
        nb -= w;
        if (c == 257) break;
        if (c == 256) {
            w = 9, next = 258, last = -1;
            continue;
        }
        int s = 0, q = c;
        if (last < 0) {
            if (c > 255) break;
        } else if (c >= next) {
            if (c > next) break;
            st[s++] = first, q = last;
        }
        while (q > 257 && s < 4190) st[s++] = ch[q], q = pre[q];
        st[s++] = first = q;
        if (last >= 0 && next < 4096) pre[next] = last, ch[next++] = first;
        last = c;
        while (s && k < max) o[k++] = st[--s];
        w = next >= 2047 ? 12 : next >= 1023 ? 11 : next >= 511 ? 10 : 9;
    }
    return k;
}

static bool unpack(const struct tif *t, u32 at, u32 n, u8 *o, size_t row, int w, int h) {  // one strip or tile
    if (at >= t->n) return false;
    n = MIN((size_t)n, t->n - at);
    const u8 *p = t->d + at;
    u8 *turned = NULL;
    if (t->fill == 2 && t->comp != 7) {
        turned = malloc(n + 1);
        for (u32 i = 0; i < n; i++) turned[i] = (p[i] * 0x0202020202ULL & 0x010884422010ULL) % 1023;
        p = turned;
    }
    size_t all = row * h;
    bool ok = true;
    switch (t->comp) {
    case 1: memcpy(o, p, MIN((size_t)n, all)); break;
    case 5: lzw(p, n, o, all); break;
    case 8:
    case 32946: {
        mz_ulong l = all;
        mz_stream z = { .next_in = p, .avail_in = n, .next_out = o, .avail_out = l };
        ok = mz_inflateInit(&z) == MZ_OK;
        if (ok) mz_inflate(&z, MZ_SYNC_FLUSH), mz_inflateEnd(&z);
        break;
    }
    case 32773:
        for (size_t i = 0, k = 0; i < n && k < all;) {
            int c = (signed char)p[i++];
            if (c >= 0)
                for (c++; c-- && i < n && k < all;) o[k++] = p[i++];
            else if (c != -128 && i < n) {
                for (c = 1 - c; c-- && k < all;) o[k++] = p[i];
                i++;
            }
        }
        break;
    case 4: fax_bitmap(p, n, o, w, h, row); break;
    case 7: {
        size_t tn = 0;
        const u8 *tab = bytes(t, 347, &tn);
        u8 *j = malloc(n + tn + 4);
        size_t k = 0;
        if (tab && tn > 4 && n > 2) memcpy(j, tab, tn - 2), k = tn - 2, memcpy(j + k, p + 2, n - 2), k += n - 2;
        else memcpy(j, p, n), k = n;
        struct pixin *q = pixin_open(j, k, 1);
        int W = q ? pixin_w(q) : 0, c = q ? pixin_parts(q) : 0;
        u8 *line = malloc((size_t)(W + 16) * 4);
        ok = q && c == t->spp;
        for (int y = 0; ok && y < h && y < pixin_h(q) && pixin_raw(q, line, t->photo == 6 ? -1 : 1); y++)
            memcpy(o + row * y, line, MIN(row, (size_t)W * c));
        pixin_close(q), free(line), free(j);
        break;
    }
    default: ok = false;
    }
    free(turned);
    return ok;
}

static void line8(
    const struct tif *t, const u8 *p, int count, int from, int step, u8 *o) {  // samples as numbers up to 255
    int mx = (1 << MIN(t->bits, 8)) - 1;
    bool index = t->photo == 3;
    for (int i = 0; i < count; i++, o += step) {
        int k = from + i;
        switch (t->bits) {
        case 8: *o = p[k]; break;
        case 16: *o = t->be ? p[k * 2] : p[k * 2 + 1]; break;
        case 32: {
            u32 v = t32(t, p + k * 4);
            float f;
            memcpy(&f, &v, 4);
            *o = t->fmt == 3 ? (f > 0 ? MIN(f, 1.f) * 255 + .5f : 0) : v >> 24;
            break;
        }
        default: {
            int v = p[k * t->bits / 8] >> (8 - t->bits - k * t->bits % 8) & mx;
            *o = index ? v : v * 255 / mx;
        }
        }
    }
}

static bool tif_open(struct tif *t, const u8 *d, size_t n) {
    if (n < 16 || (memcmp(d, "II*\0", 4) && memcmp(d, "MM\0*", 4))) return false;
    *t = (struct tif){ .d = d, .n = n, .be = d[0] == 'M' };
    u32 at = t32(t, d + 4);
    if (at > n - 6) return false;
    int c = t16(t, d + at);
    for (int i = 0; i < c && at + 2 + (size_t)i * 12 + 12 <= n; i++) {
        const u8 *e = d + at + 2 + i * 12;
        u32 k = t16(t, e);
        if (k >= 200 && k < 600) t->tag[k] = e;
    }
    t->w = val(t, 256, 0, 0), t->h = val(t, 257, 0, 0), t->bits = val(t, 258, 0, 1), t->comp = val(t, 259, 0, 1),
    t->photo = val(t, 262, 0, 1), t->fill = val(t, 266, 0, 1);
    t->turn = val(t, 274, 0, 1), t->spp = val(t, 277, 0, 1), t->rows = val(t, 278, 0, t->h),
    t->planar = val(t, 284, 0, 1), t->pred = val(t, 317, 0, 1), t->fmt = val(t, 339, 0, 1);
    t->extra = t->tag[338] ? (int)val(t, 338, 0, 0) : -1, t->tw = val(t, 322, 0, 0), t->th = val(t, 323, 0, 0);
    if (t->w < 1 || t->h < 1 || t->w > 100000 || t->h > 100000 || (double)t->w * t->h > MOST || t->spp < 1 ||
        t->spp > 8)
        return false;
    if (t->bits != 1 && t->bits != 2 && t->bits != 4 && t->bits != 8 && t->bits != 16 && t->bits != 32) return false;
    if (t->photo > 6 || t->photo == 4 || (t->photo == 3 && (!t->tag[320] || t->bits > 8))) return false;
    if (t->comp != 1 && t->comp != 4 && t->comp != 5 && t->comp != 7 && t->comp != 8 && t->comp != 32946 &&
        t->comp != 32773)
        return false;
    if (t->comp == 7 && (t->bits != 8 || t->planar == 2)) return false;
    if (t->comp == 4 && (t->bits != 1 || t->spp != 1)) return false;
    if (t->photo == 6 && t->comp != 7 && (t->bits != 8 || val(t, 530, 0, 2) != 1 || val(t, 530, 1, 2) != 1))
        return false;
    if ((t->photo == 2 || t->photo == 6) && t->spp < 3) return false;
    if (t->photo == 5 && t->spp < 4) return false;
    if (t->turn < 1 || t->turn > 8) t->turn = 1;
    if (t->rows < 1 || t->rows > t->h) t->rows = t->h;
    return !t->tw || (t->tw > 0 && t->th > 0 && t->tw <= 65536 && t->th <= 65536);
}

static bool tiff(const u8 *d, size_t n, int *w, int *h, struct image **out) {
    struct tif *t = malloc(sizeof(*t));
    if (!tif_open(t, d, n)) return free(t), false;
    *w = t->turn > 4 ? t->h : t->w, *h = t->turn > 4 ? t->w : t->h;
    if (!out) return free(t), true;
    struct image *m = image_new(t->w, t->h);
    int bw = t->tw ? t->tw : t->w, bh = t->tw ? t->th : t->rows, across = (t->w + bw - 1) / bw,
        down = (t->h + bh - 1) / bh,
        base = t->photo == 2 || t->photo == 6 ? 3
        : t->photo == 5                       ? 4
                                              : 1,
        got = 0;
    int planes = t->planar == 2 ? t->spp : 1, inrow = t->planar == 2 ? 1 : t->spp;
    size_t row = ((size_t)bw * inrow * t->bits + 7) / 8;
    int at = t->tw ? 324 : 273, len = t->tw ? 325 : 279;
    bool al = t->spp > base && t->extra > 0 && t->extra < 3;
    u8 *raw = (double)row * bh < 1.5e9 ? malloc(row * bh + 8) : NULL,
       *all = planes > 1 ? malloc((size_t)bw * bh * t->spp) : malloc((size_t)bw * t->spp);
    for (int b = 0; m && raw && all && b < across * down; b++) {
        int x0 = b % across * bw, y0 = b / across * bh, H = t->tw ? bh : MIN(bh, t->h - y0);
        bool ok = true;
        for (int p = 0; p < planes; p++) {
            int i = b + p * across * down;
            memset(raw, 0, row * bh);
            u32 from = val(t, at, i, 0), size = val(t, len, i, t->n - MIN(from, t->n));
            if (!from || !unpack(t, from, size, raw, row, bw, H)) {
                ok = false;
                break;
            }
            if (t->pred == 2 && (t->comp == 5 || t->comp == 8 || t->comp == 32946))
                for (int y = 0; y < H; y++) {
                    u8 *q = raw + row * y;
                    if (t->bits == 8)
                        for (size_t k = inrow; k < row; k++) q[k] += q[k - inrow];
                    else if (t->bits == 16)
                        for (size_t k = inrow; k < row / 2; k++) {
                            u32 v = t16(t, q + k * 2) + t16(t, q + (k - inrow) * 2);
                            q[k * 2 + t->be] = v, q[k * 2 + !t->be] = v >> 8;
                        }
                }
            if (planes > 1)
                for (int y = 0; y < H; y++) line8(t, raw + row * y, bw, 0, t->spp, all + (size_t)y * bw * t->spp + p);
        }
        if (!ok) continue;
        got++;
        for (int y = 0; y < H && y0 + y < t->h; y++) {
            const u8 *q = all;
            if (planes > 1) q = all + (size_t)y * bw * t->spp;
            else line8(t, raw + row * y, bw * t->spp, 0, 1, all);
            u32 *o = m->px + (size_t)(y0 + y) * t->w + x0;
            for (int x = 0; x < bw && x0 + x < t->w; x++, q += t->spp) {
                int r, g, bl, a = al ? q[base] : 255;
                switch (t->photo) {
                case 0: r = g = bl = 255 - q[0]; break;
                case 1: r = g = bl = q[0]; break;
                case 3: {
                    int k = 1 << t->bits;
                    r = val(t, 320, q[0], 0) >> 8, g = val(t, 320, k + q[0], 0) >> 8,
                    bl = val(t, 320, 2 * k + q[0], 0) >> 8;
                    break;
                }
                case 5:
                    r = (255 - q[0]) * (255 - q[3]) / 255, g = (255 - q[1]) * (255 - q[3]) / 255,
                    bl = (255 - q[2]) * (255 - q[3]) / 255;
                    break;
                case 6:
                    if (t->comp != 7) {
                        float Y = q[0], cb = q[1] - 128, cr = q[2] - 128;
                        r = clampf(Y + 1.402f * cr + .5f, 0, 255),
                        g = clampf(Y - .344136f * cb - .714136f * cr + .5f, 0, 255),
                        bl = clampf(Y + 1.772f * cb + .5f, 0, 255);
                        break;
                    }  // else fall through: the reader of JPEG files has mixed them
                    /* fall through */
                default: r = q[0], g = q[1], bl = q[2];
                }
                u32 c = (u32)a << 24 | r << 16 | g << 8 | bl;
                o[x] = a == 255     ? c
                    : t->extra == 1 ? (u32)a << 24 | MIN(r, a) << 16 | MIN(g, a) << 8 | MIN(bl, a)
                                    : premul(c);
            }
        }
    }
    free(raw), free(all);
    int turn = t->turn;
    free(t);
    if (!got) return image_free(m), false;
    if (turn > 1) {
        struct image *q = image_turn(m, turn);
        if (q) image_free(m), m = q;
    }
    *out = m;
    return true;
}

// ---- all
// ------------------------------------------------------------------------------------------------------------------
bool pix_more(const void *data, size_t n, int *w, int *h, struct image **m) {
    const u8 *d = data;
    if (m) *m = NULL;
    if (n < 12) return false;
    if (!memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return webp(d, n, w, h, m);
    return qoi(d, n, w, h, m) || tiff(d, n, w, h, m) || ico(d, n, w, h, m) || meta_more(d, n, w, h, m) ||
        svg_more(d, n, w, h, m);
}
