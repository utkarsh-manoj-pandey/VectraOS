// SPDX-License-Identifier: GPL-3.0-or-later
// Picture files, written row by row, see pixout.h
#include "pixout.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "webp/encode.h"

enum { BUF = 32768 };

struct pixout {
    int kind, w, h, y, pass, passes, ch;  // ch: bytes of a pixel in the file
    struct pohow how;
    char path[PATH_MAX], part[PATH_MAX];
    int fd, err;
    u8 *buf;
    int n;
    i64 at;  // bytes written
    u8 *row, *old, *best, *try_;
    bool (*rows)(struct pixout *, const u32 *);
    void (*end)(struct pixout *);
    // PNG
    mz_stream z;
    u8 *zout;
    bool zon;
    // JPEG
    float dq[2][64];
    u16 hc[4][256];
    u8 hl[4][256], *pl[3];
    int sub, mw, inrow, pred[3], bits;
    u32 acc;
    // QOI, TGA
    u32 seen[64], prev;
    int run;
    void *more;  // GIF, TIFF, WebP, ICO
    void (*drop)(struct pixout *);
};

static const struct {
    const char *name, *ext, *others;
} KIND[NPO] = { [PO_PNG] = { "PNG", "png", "png" },
    [PO_JPEG] = { "JPEG", "jpg", "jpg jpeg jpe jfif" },
    [PO_WEBP] = { "WebP", "webp", "webp" },
    [PO_GIF] = { "GIF", "gif", "gif" },
    [PO_TIFF] = { "TIFF", "tiff", "tif tiff" },
    [PO_BMP] = { "BMP", "bmp", "bmp dib" },
    [PO_TGA] = { "TGA", "tga", "tga" },
    [PO_PPM] = { "PPM", "ppm", "ppm pnm pgm" },
    [PO_QOI] = { "QOI", "qoi", "qoi" },
    [PO_ICO] = { "Icon", "ico", "ico" } };

const char *po_ext(int k) { return KIND[k].ext; }
const char *po_name(int k) { return KIND[k].name; }

int po_kind(const char *path) {
    for (int i = 0; i < NPO; i++)
        if (ext_in(path, KIND[i].others)) return i;
    return -1;
}

// ---- bytes
// --------------------------------------------------------------------------------------------------------------
static void flush_(struct pixout *p) {
    for (int i = 0; i < p->n && !p->err;) {
        ssize_t k = write(p->fd, p->buf + i, p->n - i);
        if (k < 0 && errno != EINTR) p->err = errno;
        if (k > 0) i += k;
    }
    p->n = 0;
}

static void put(struct pixout *p, const void *b, size_t n) {
    p->at += n;
    while (n) {
        size_t k = MIN(n, (size_t)(BUF - p->n));
        memcpy(p->buf + p->n, b, k);
        p->n += k, b = (const u8 *)b + k, n -= k;
        if (p->n == BUF) flush_(p);
    }
}

static void put1(struct pixout *p, int b) {
    p->buf[p->n++] = b, p->at++;
    if (p->n == BUF) flush_(p);
}

static void le16(u8 *b, u32 v) { b[0] = v, b[1] = v >> 8; }
static void le32(u8 *b, u32 v) { le16(b, v), le16(b + 2, v >> 16); }
static void be16(u8 *b, u32 v) { b[0] = v >> 8, b[1] = v; }
static void be32(u8 *b, u32 v) { be16(b, v >> 16), be16(b + 2, v); }

// a row as R G B, R G B A or grey, on paper when the file has no transparent parts
static void plain(const struct pixout *p, const u32 *s, u8 *o) {
    u32 paper = p->how.paper ? p->how.paper : 0xFFFFFF;
    int pr = paper >> 16 & 255, pg = paper >> 8 & 255, pb = paper & 255;
    for (int x = 0; x < p->w; x++, o += p->ch) {
        u32 c = s[x], a = c >> 24;
        int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
        if (a < 255) {
            if (p->ch == 4) {
                if (a)
                    r = MIN(255, (r * 255 + a / 2) / a), g = MIN(255, (g * 255 + a / 2) / a),
                    b = MIN(255, (b * 255 + a / 2) / a);
                else r = g = b = 0;
            } else
                r += (pr * (255 - a) + 127) / 255, g += (pg * (255 - a) + 127) / 255, b += (pb * (255 - a) + 127) / 255;
        }
        if (p->ch == 1) o[0] = (r * 77 + g * 151 + b * 28 + 128) >> 8;
        else {
            o[0] = r, o[1] = g, o[2] = b;
            if (p->ch == 4) o[3] = a;
        }
    }
}

// ---- PNG
// --------------------------------------------------------------------------------------------------------------
static void chunk(struct pixout *p, const char *name, const u8 *b, u32 n) {
    u8 q[4];
    be32(q, n), put(p, q, 4), put(p, name, 4), put(p, b, n);
    u32 c = mz_crc32(mz_crc32(MZ_CRC32_INIT, (const u8 *)name, 4), b, n);
    be32(q, c), put(p, q, 4);
}

static void squeeze(struct pixout *p, const u8 *b, u32 n, bool last) {
    p->z.next_in = b, p->z.avail_in = n;
    while (true) {
        int k = mz_deflate(&p->z, last ? MZ_FINISH : MZ_NO_FLUSH);
        if (!p->z.avail_out || (last && p->z.avail_out < BUF)) {
            chunk(p, "IDAT", p->zout, BUF - p->z.avail_out);
            p->z.next_out = p->zout, p->z.avail_out = BUF;
        }
        if (k == MZ_STREAM_END || (!last && !p->z.avail_in) || k < 0) break;
    }
}

static bool png_row(struct pixout *p, const u32 *s) {
    int n = p->w * p->ch, c = p->ch;
    plain(p, s, p->row);
    long least = LONG_MAX;
    for (int f = 0; f < 5; f++) {  // the one with the smallest numbers
        u8 *o = p->try_;
        long sum = 0;
        *o++ = f;
        for (int i = 0; i < n; i++) {
            int a = i >= c ? p->row[i - c] : 0, b = p->old[i], d = i >= c ? p->old[i - c] : 0, v = p->row[i];
            if (f == 1) v -= a;
            else if (f == 2) v -= b;
            else if (f == 3) v -= (a + b) >> 1;
            else if (f == 4) {
                int x = b - d, y = a - d, z = x + y;
                x = abs(x), y = abs(y), z = abs(z);
                v -= x <= y && x <= z ? a : y <= z ? b : d;
            }
            o[i] = v, sum += abs((signed char)v);
        }
        if (sum < least) {
            least = sum;
            u8 *t = p->best;
            p->best = p->try_, p->try_ = t;
        }
    }
    squeeze(p, p->best, n + 1, false);
    u8 *t = p->old;
    p->old = p->row, p->row = t;
    return true;
}

static void png_end(struct pixout *p) { squeeze(p, NULL, 0, true), chunk(p, "IEND", NULL, 0); }

static bool png_start(struct pixout *p) {
    u8 h[13];
    p->ch = p->how.alpha ? 4 : p->how.grey ? 1 : 3;
    put(p, "\x89PNG\r\n\x1a\n", 8);
    be32(h, p->w), be32(h + 4, p->h), h[8] = 8, h[9] = p->ch == 4 ? 6 : p->ch == 1 ? 0 : 2, h[10] = h[11] = h[12] = 0;
    chunk(p, "IHDR", h, 13);
    if (p->how.dpi > 0) {
        u32 m = lrintf(p->how.dpi / .0254f);
        be32(h, m), be32(h + 4, m), h[8] = 1, chunk(p, "pHYs", h, 9);
    }
    size_t n = (size_t)p->w * p->ch + 1;
    p->row = calloc(4, n), p->zout = malloc(BUF);
    if (!p->row || !p->zout || mz_deflateInit2(&p->z, 6, MZ_DEFLATED, 15, 9, MZ_DEFAULT_STRATEGY) != MZ_OK)
        return false;
    p->old = p->row + n, p->best = p->old + n, p->try_ = p->best + n;
    p->z.next_out = p->zout, p->z.avail_out = BUF, p->zon = true;
    p->rows = png_row, p->end = png_end;
    return true;
}

// ---- JPEG
// -------------------------------------------------------------------------------------------------------------
static const u8 ZIG[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27,
    20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31,
    39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const u8 QT[2][64] = { { 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57,
                                  69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55,
                                  64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100,
                                  103, 99 },
    { 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99 } };
// the usual codes: how many of each length, then what they stand for. 0 1: brightness, 2 3: colour; first DC, then AC
static const u8 HN[4][16] = { { 0, 1, 5, 1, 1, 1, 1, 1, 1 }, { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D },
    { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 } };
static const u8 HV[4][162] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
    { 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14,
        0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82,
        0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38,
        0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A,
        0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84,
        0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4,
        0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
        0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3,
        0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA },
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
    { 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32,
        0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A,
        0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37,
        0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
        0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82,
        0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2,
        0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2,
        0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2,
        0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA } };

static void bits(struct pixout *p, u32 v, int n) {
    p->bits += n, p->acc |= v << (24 - p->bits);
    while (p->bits >= 8) {
        int b = p->acc >> 16 & 255;
        put1(p, b);
        if (b == 255) put1(p, 0);
        p->acc <<= 8, p->bits -= 8;
    }
}

static void dct(float *d, int step) {  // eight numbers, after Arai, Agui and Nakajima
    float a = d[0], b = d[step], c = d[2 * step], e = d[3 * step], f = d[4 * step], g = d[5 * step], h = d[6 * step],
          i = d[7 * step];
    float t0 = a + i, t7 = a - i, t1 = b + h, t6 = b - h, t2 = c + g, t5 = c - g, t3 = e + f, t4 = e - f;
    float x0 = t0 + t3, x3 = t0 - t3, x1 = t1 + t2, x2 = t1 - t2, z1 = (x2 + x3) * .707106781f;
    d[0] = x0 + x1, d[4 * step] = x0 - x1, d[2 * step] = x3 + z1, d[6 * step] = x3 - z1;
    x0 = t4 + t5, x1 = t5 + t6, x2 = t6 + t7;
    float z5 = (x0 - x2) * .382683433f, z2 = .5411961f * x0 + z5, z4 = 1.306562965f * x2 + z5, z3 = x1 * .707106781f,
          u = t7 + z3, v = t7 - z3;
    d[5 * step] = v + z2, d[3 * step] = v - z2, d[step] = u + z4, d[7 * step] = u - z4;
}

static void block(struct pixout *p, const u8 *s, int stride, int part) {
    float d[64];
    int q[64], t = part ? 1 : 0, last = 63;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) d[y * 8 + x] = s[y * stride + x] - 128.f;
    for (int i = 0; i < 8; i++) dct(d + i * 8, 1);
    for (int i = 0; i < 8; i++) dct(d + i, 8);
    for (int i = 0; i < 64; i++) q[i] = lrintf(d[ZIG[i]] * p->dq[t][ZIG[i]]);
    while (last && !q[last]) last--;
    int v = q[0] - p->pred[part], a = abs(v), n = a ? 32 - __builtin_clz(a) : 0, h = 2 * t;
    p->pred[part] = q[0];
    bits(p, p->hc[h][n], p->hl[h][n]);
    if (n) bits(p, (v < 0 ? v - 1 : v) & ((1 << n) - 1), n);
    for (int i = 1, z = 0; i <= last; i++) {
        if (!q[i]) {
            z++;
            continue;
        }
        for (; z > 15; z -= 16) bits(p, p->hc[h + 1][0xF0], p->hl[h + 1][0xF0]);
        v = CLAMP(q[i], -1023, 1023), a = abs(v), n = 32 - __builtin_clz(a);
        bits(p, p->hc[h + 1][z << 4 | n], p->hl[h + 1][z << 4 | n]), bits(p, (v < 0 ? v - 1 : v) & ((1 << n) - 1), n);
        z = 0;
    }
    if (last < 63) bits(p, p->hc[h + 1][0], p->hl[h + 1][0]);
}

static void jpeg_band(struct pixout *p) {  // a row of blocks is complete
    int m = 8 * p->sub, W = p->mw * m;
    for (int y = p->inrow; y < m; y++)
        for (int c = 0; c < p->ch; c++) memcpy(p->pl[c] + (size_t)y * W, p->pl[c] + (size_t)(y - 1) * W, W);
    if (p->sub == 2 && p->ch == 3)
        for (int c = 1; c < 3; c++)
            for (int y = 0; y < 8; y++) {
                u8 *o = p->pl[c] + (size_t)y * W;
                const u8 *a = p->pl[c] + (size_t)2 * y * W, *b = a + W;
                for (int x = 0; x < W / 2; x++) o[x] = (a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2;
            }
    for (int i = 0; i < p->mw; i++) {
        for (int y = 0; y < p->sub; y++)
            for (int x = 0; x < p->sub; x++) block(p, p->pl[0] + (size_t)y * 8 * W + i * m + x * 8, W, 0);
        for (int c = 1; c < p->ch; c++) block(p, p->pl[c] + i * 8, W, c);
    }
    p->inrow = 0;
}

static bool jpeg_row(struct pixout *p, const u32 *s) {
    int m = 8 * p->sub, W = p->mw * m;
    u8 *y = p->pl[0] + (size_t)p->inrow * W, *u = p->ch == 3 ? p->pl[1] + (size_t)p->inrow * W : NULL,
       *v = u ? p->pl[2] + (size_t)p->inrow * W : NULL;
    plain(p, s, p->row);
    if (p->ch == 1) memcpy(y, p->row, p->w);
    else
        for (int x = 0; x < p->w; x++) {
            int r = p->row[3 * x], g = p->row[3 * x + 1], b = p->row[3 * x + 2];
            y[x] = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
            u[x] = (-11059 * r - 21709 * g + 32768 * b + (128 << 16) + 32767) >> 16;
            v[x] = (32768 * r - 27439 * g - 5329 * b + (128 << 16) + 32767) >> 16;
        }
    memset(y + p->w, y[p->w - 1], W - p->w);
    if (u) memset(u + p->w, u[p->w - 1], W - p->w), memset(v + p->w, v[p->w - 1], W - p->w);
    if (++p->inrow == m) jpeg_band(p);
    return true;
}

static void jpeg_end(struct pixout *p) {
    if (p->inrow) jpeg_band(p);
    if (p->bits) bits(p, 127, 7);
    put(p, "\xFF\xD9", 2);
}

static bool jpeg_start(struct pixout *p) {
    static const float AAN[8] = { 1, 1.387039845f, 1.306562965f, 1.175875602f, 1, .785694958f, .5411961f, .275899379f };
    int q = CLAMP(p->how.quality ? p->how.quality : 88, 1, 100), k = q < 50 ? 5000 / q : 200 - 2 * q,
        dpi = lrintf(p->how.dpi);
    p->ch = p->how.grey ? 1 : 3, p->sub = p->ch == 3 && q < 92 ? 2 : 1, p->mw = (p->w + 8 * p->sub - 1) / (8 * p->sub);
    u8 b[600];
    put(p, "\xFF\xD8\xFF\xE0\0\x10JFIF\0\1\1", 13), b[0] = dpi > 0, be16(b + 1, MAX(dpi, 1)), be16(b + 3, MAX(dpi, 1)),
                                                    b[5] = b[6] = 0, put(p, b, 7);
    for (int t = 0; t < (p->ch == 3 ? 2 : 1); t++) {
        u8 v[64];
        for (int i = 0; i < 64; i++)
            v[i] = CLAMP((QT[t][i] * k + 50) / 100, 1, 255), p->dq[t][i] = 1 / (v[i] * AAN[i >> 3] * AAN[i & 7] * 8);
        be16(b, 0xFFDB), be16(b + 2, 67), b[4] = t;
        for (int i = 0; i < 64; i++) b[5 + i] = v[ZIG[i]];
        put(p, b, 69);
    }
    be16(b, 0xFFC0), be16(b + 2, 8 + 3 * p->ch), b[4] = 8, be16(b + 5, p->h), be16(b + 7, p->w), b[9] = p->ch;
    for (int c = 0; c < p->ch; c++)
        b[10 + 3 * c] = c + 1, b[11 + 3 * c] = c || p->sub == 1 ? 0x11 : 0x22, b[12 + 3 * c] = c > 0;
    put(p, b, 10 + 3 * p->ch);
    for (int t = 0; t < (p->ch == 3 ? 4 : 2); t++) {
        int n = 0, code = 0, at = 0;
        for (int i = 0; i < 16; i++) n += HN[t][i];
        be16(b, 0xFFC4), be16(b + 2, 19 + n), b[4] = t >> 1 | (t & 1) << 4, memcpy(b + 5, HN[t], 16),
                                              memcpy(b + 21, HV[t], n), put(p, b, 21 + n);
        for (int i = 0; i < 16; i++, code <<= 1)
            for (int j = 0; j < HN[t][i]; j++) p->hc[t][HV[t][at]] = code++, p->hl[t][HV[t][at++]] = i + 1;
    }
    be16(b, 0xFFDA), be16(b + 2, 6 + 2 * p->ch), b[4] = p->ch;
    for (int c = 0; c < p->ch; c++) b[5 + 2 * c] = c + 1, b[6 + 2 * c] = c ? 0x11 : 0;
    b[5 + 2 * p->ch] = 0, b[6 + 2 * p->ch] = 63, b[7 + 2 * p->ch] = 0, put(p, b, 8 + 2 * p->ch);
    size_t W = (size_t)p->mw * 8 * p->sub * 8 * p->sub;
    p->row = malloc((size_t)p->w * 3), p->pl[0] = malloc(W * p->ch);
    if (!p->row || !p->pl[0]) return false;
    for (int c = 1; c < p->ch; c++) p->pl[c] = p->pl[0] + c * W;
    p->rows = jpeg_row, p->end = jpeg_end;
    return true;
}

// ---- the simple ones
// --------------------------------------------------------------------------------------------------------
static bool bmp_row(struct pixout *p, const u32 *s) {  // the last row comes first
    size_t n = ((size_t)p->w * p->ch + 3) & ~(size_t)3;
    plain(p, s, p->row);
    for (int x = 0; x < p->w; x++) {
        u8 *o = p->row + x * p->ch, t = o[0];
        o[0] = o[2], o[2] = t;
    }
    memset(p->row + p->w * p->ch, 0, n - p->w * p->ch);
    if (pwrite(p->fd, p->row, n, p->at + (i64)(p->h - 1 - p->y) * n) != (ssize_t)n) p->err = errno ? errno : ENOSPC;
    return true;
}

static bool bmp_start(struct pixout *p) {
    u8 h[122] = { 'B', 'M' };
    p->ch = p->how.alpha ? 4 : 3;
    u32 n = p->ch == 4 ? 122 : 54, m = p->how.dpi > 0 ? lrintf(p->how.dpi / .0254f) : 0;
    u64 all = (((u64)p->w * p->ch + 3) & ~3ull) * p->h;
    if (all + n > UINT32_MAX) return false;
    le32(h + 2, all + n), le32(h + 10, n), le32(h + 14, n - 14), le32(h + 18, p->w), le32(h + 22, p->h),
        le16(h + 26, 1), le16(h + 28, p->ch * 8);
    le32(h + 30, p->ch == 4 ? 3 : 0), le32(h + 34, all), le32(h + 38, m), le32(h + 42, m);
    if (p->ch == 4)
        le32(h + 54, 0xFF0000), le32(h + 58, 0xFF00), le32(h + 62, 0xFF), le32(h + 66, 0xFF000000),
            memcpy(h + 70, "BGRs", 4);
    put(p, h, n), flush_(p);
    p->row = malloc((size_t)p->w * p->ch + 8), p->rows = bmp_row;
    return p->row;
}

static bool tga_row(struct pixout *p, const u32 *s) {
    int c = p->ch;
    plain(p, s, p->row);
    for (int x = 0; x < p->w; x++) {
        u8 *o = p->row + x * c, t = o[0];
        o[0] = o[2], o[2] = t;
    }
#define SAME(a, b) (!memcmp(p->row + (a) * c, p->row + (b) * c, c))
    for (int x = 0; x < p->w;) {
        int n = 1;
        while (x + n < p->w && n < 128 && SAME(x, x + n)) n++;
        if (n > 1) put1(p, 127 + n), put(p, p->row + x * c, c);
        else {
            while (x + n < p->w && n < 128 && !(x + n + 1 < p->w && SAME(x + n, x + n + 1))) n++;
            put1(p, n - 1), put(p, p->row + x * c, (size_t)n * c);
        }
        x += n;
    }
#undef SAME
    return true;
}

static void tga_end(struct pixout *p) { put(p, "\0\0\0\0\0\0\0\0TRUEVISION-XFILE.\0", 26); }

static bool tga_start(struct pixout *p) {
    u8 h[18] = { 0 };
    p->ch = p->how.alpha ? 4 : 3;
    if (p->w > 65535 || p->h > 65535) return false;
    h[2] = 10, le16(h + 12, p->w), le16(h + 14, p->h), h[16] = p->ch * 8, h[17] = p->ch == 4 ? 0x28 : 0x20;
    put(p, h, 18);
    p->row = malloc((size_t)p->w * p->ch), p->rows = tga_row, p->end = tga_end;
    return p->row;
}

static bool ppm_row(struct pixout *p, const u32 *s) {
    return plain(p, s, p->row), put(p, p->row, (size_t)p->w * p->ch), true;
}

static bool ppm_start(struct pixout *p) {
    char h[60];
    p->ch = p->how.grey ? 1 : 3;
    put(p, h, snprintf(h, sizeof(h), "P%d\n%d %d\n255\n", p->how.grey ? 5 : 6, p->w, p->h));
    p->row = malloc((size_t)p->w * 3), p->rows = ppm_row;
    return p->row;
}

static bool qoi_row(struct pixout *p, const u32 *s) {
    plain(p, s, p->row);
    for (int x = 0; x < p->w; x++) {
        const u8 *b = p->row + x * p->ch;
        u32 a = p->ch == 4 ? b[3] : 255, c = a << 24 | b[0] << 16 | b[1] << 8 | b[2], l = p->prev;
        if (c == l) {
            if (++p->run == 62) put1(p, 0xC0 | (p->run - 1)), p->run = 0;
            continue;
        }
        if (p->run) put1(p, 0xC0 | (p->run - 1)), p->run = 0;
        int k = (b[0] * 3 + b[1] * 5 + b[2] * 7 + a * 11) % 64;
        if (p->seen[k] == c) put1(p, k);
        else {
            p->seen[k] = c;
            if (a != l >> 24) put1(p, 0xFF), put(p, b, 3), put1(p, a);
            else {
                int r = (signed char)(b[0] - (l >> 16)), g = (signed char)(b[1] - (l >> 8)),
                    bl = (signed char)(b[2] - l), rg = r - g, bg = bl - g;
                if (r > -3 && r < 2 && g > -3 && g < 2 && bl > -3 && bl < 2)
                    put1(p, 0x40 | (r + 2) << 4 | (g + 2) << 2 | (bl + 2));
                else if (rg > -9 && rg < 8 && g > -33 && g < 32 && bg > -9 && bg < 8)
                    put1(p, 0x80 | (g + 32)), put1(p, (rg + 8) << 4 | (bg + 8));
                else put1(p, 0xFE), put(p, b, 3);
            }
        }
        p->prev = c;
    }
    return true;
}

static void qoi_end(struct pixout *p) {
    if (p->run) put1(p, 0xC0 | (p->run - 1));
    put(p, "\0\0\0\0\0\0\0\1", 8);
}

static bool qoi_start(struct pixout *p) {
    u8 h[14] = "qoif";
    p->ch = p->how.alpha ? 4 : 3;
    be32(h + 4, p->w), be32(h + 8, p->h), h[12] = p->ch, h[13] = 0, put(p, h, 14);
    p->prev = 0xFF000000, p->row = malloc((size_t)p->w * 4), p->rows = qoi_row, p->end = qoi_end;
    return p->row;
}

// ---- TIFF: strips, each squeezed by itself
// ----------------------------------------------------------------------------------
struct tifout {
    int rows, have, n;  // of a strip
    u8 *raw, *z;
    mz_ulong most;
    u32 *at, *len;
};

static bool tiff_row(struct pixout *p, const u32 *s) {
    struct tifout *t = p->more;
    size_t row = (size_t)p->w * p->ch;
    u8 *o = t->raw + row * t->have;
    plain(p, s, o);
    for (size_t i = row - 1; i >= (size_t)p->ch; i--) o[i] -= o[i - p->ch];
    if (++t->have == t->rows || p->y + 1 == p->h) {
        mz_ulong n = t->most;
        if (mz_compress2(t->z, &n, t->raw, row * t->have, 6) != MZ_OK) return p->err = ENOMEM, false;
        t->at[t->n] = p->at, t->len[t->n++] = n, t->have = 0;
        put(p, t->z, n);
        if (p->at & 1) put1(p, 0);
    }
    return true;
}

static void tag(struct pixout *p, int id, int kind, u32 n, u32 v) {
    u8 e[12];
    le16(e, id), le16(e + 2, kind), le32(e + 4, n), le32(e + 8, v);
    put(p, e, 12);
}

static void tiff_end(struct pixout *p) {
    struct tifout *t = p->more;
    u8 b[8];
    u32 bits = p->at, dpi = p->how.dpi > 0 ? p->how.dpi * 100 + .5f : 7200;
    for (int i = 0; i < 4; i++) le16(b, 8), put(p, b, 2);
    u32 res = p->at;
    le32(b, dpi), le32(b + 4, 100), put(p, b, 8);
    u32 at = p->at;
    for (int i = 0; i < t->n; i++) le32(b, t->at[i]), put(p, b, 4);
    u32 len = p->at;
    for (int i = 0; i < t->n; i++) le32(b, t->len[i]), put(p, b, 4);
    u32 list = p->at;
    int k = 14 + (p->ch == 4);
    le16(b, k), put(p, b, 2);
    tag(p, 256, 4, 1, p->w), tag(p, 257, 4, 1, p->h), tag(p, 258, 3, p->ch, p->ch == 1 ? 8 : bits),
        tag(p, 259, 3, 1, 8), tag(p, 262, 3, 1, p->ch == 1 ? 1 : 2);
    tag(p, 273, 4, t->n, t->n == 1 ? t->at[0] : at), tag(p, 277, 3, 1, p->ch), tag(p, 278, 4, 1, t->rows),
        tag(p, 279, 4, t->n, t->n == 1 ? t->len[0] : len);
    tag(p, 282, 5, 1, res), tag(p, 283, 5, 1, res), tag(p, 284, 3, 1, 1), tag(p, 296, 3, 1, 2), tag(p, 317, 3, 1, 2);
    if (p->ch == 4) tag(p, 338, 3, 1, 2);
    put(p, "\0\0\0", 4);
    flush_(p);
    le32(b, list);
    if (!p->err && pwrite(p->fd, b, 4, 4) != 4) p->err = errno;
}

static void tiff_drop(struct pixout *p) {
    struct tifout *t = p->more;
    if (t) free(t->raw), free(t->z), free(t->at), free(t->len), free(t);
}

static bool tiff_start(struct pixout *p) {
    struct tifout *t = p->more = calloc(1, sizeof(*t));
    p->ch = p->how.grey ? 1 : p->how.alpha ? 4 : 3, p->drop = tiff_drop, p->rows = tiff_row, p->end = tiff_end;
    size_t row = (size_t)p->w * p->ch;
    t->rows = CLAMP((int)(131072 / row), 1, p->h), t->most = mz_compressBound(row * t->rows);
    int n = (p->h + t->rows - 1) / t->rows;
    t->raw = malloc(row * t->rows), t->z = malloc(t->most), t->at = malloc(n * 4), t->len = malloc(n * 4);
    put(p, "II*\0\0\0\0", 8);
    return t->raw && t->z && t->at && t->len;
}

// ---- GIF: the first time the colours are counted, the second time the picture is written
// ----------------------------------------
struct gifout {
    u32 count[32768];
    u16 near[32768];  // the entry of the palette for a colour, 0xFFFF: not known yet
    u32 exact[512];   // up to 256 colours as they are, a table of places; 0: free
    u16 place[512];
    int nex;
    bool many, clear, ready;
    u8 pal[256][3];
    int n, none, bits;  // none: the transparent entry, -1
    int *err[2];
    // LZW
    u32 key[8192];
    u16 code[8192];
    int next, width, cur;
    u32 acc;
    int nb;
    u8 sub[256];
};

static int gif_slot(struct gifout *g, u32 c) {
    u32 h = (c * 2654435761u) >> 23;
    while (g->exact[h] && g->exact[h] != (c | 0xFF000000)) h = (h + 1) & 511;
    return h;
}

struct gbox {
    u8 lo[3], hi[3];
    u32 n;
};

static void gif_shrink(const struct gifout *g, struct gbox *b) {
    u8 lo[3] = { 31, 31, 31 }, hi[3] = { 0 };
    b->n = 0;
    for (int r = b->lo[0]; r <= b->hi[0]; r++)
        for (int y = b->lo[1]; y <= b->hi[1]; y++)
            for (int z = b->lo[2]; z <= b->hi[2]; z++) {
                u32 c = g->count[r << 10 | y << 5 | z];
                if (!c) continue;
                b->n += c;
                lo[0] = MIN(lo[0], r), hi[0] = MAX(hi[0], r), lo[1] = MIN(lo[1], y), hi[1] = MAX(hi[1], y),
                lo[2] = MIN(lo[2], z), hi[2] = MAX(hi[2], z);
            }
    if (b->n) memcpy(b->lo, lo, 3), memcpy(b->hi, hi, 3);
}

static void gif_palette(struct gifout *g) {
    int most = 255 + !g->clear;
    if (!g->many) {
        for (int i = 0; i < 512; i++)
            if (g->exact[i])
                g->pal[g->n][0] = g->exact[i] >> 16, g->pal[g->n][1] = g->exact[i] >> 8, g->pal[g->n][2] = g->exact[i],
                g->place[i] = g->n++;
    } else {
        struct gbox b[256] = { { .hi = { 31, 31, 31 } } };
        int n = 1;
        gif_shrink(g, &b[0]);
        while (n < most) {  // the largest one is cut in two
            int best = -1, ax = 0;
            double score = 0;
            for (int i = 0; i < n; i++)
                for (int k = 0; k < 3; k++) {
                    double s = (b[i].hi[k] - b[i].lo[k]) * (k == 1 ? 1.3 : k ? .8 : 1) * pow(b[i].n, .5);
                    if (s > score) score = s, best = i, ax = k;
                }
            if (best < 0) break;
            struct gbox *a = &b[best], *c = &b[n];
            u32 line[32] = { 0 }, half = 0;
            for (int r = a->lo[0]; r <= a->hi[0]; r++)
                for (int y = a->lo[1]; y <= a->hi[1]; y++)
                    for (int z = a->lo[2]; z <= a->hi[2]; z++)
                        line[ax == 0 ? r : ax == 1 ? y : z] += g->count[r << 10 | y << 5 | z];
            int cut = a->lo[ax];
            for (; cut < a->hi[ax] - 1 && half + line[cut] < a->n / 2; cut++) half += line[cut];
            *c = *a, a->hi[ax] = cut, c->lo[ax] = cut + 1;
            gif_shrink(g, a), gif_shrink(g, c);
            n++;
        }
        for (int i = 0; i < n; i++) {
            double s[3] = { 0 }, w = 0;
            for (int r = b[i].lo[0]; r <= b[i].hi[0]; r++)
                for (int y = b[i].lo[1]; y <= b[i].hi[1]; y++)
                    for (int z = b[i].lo[2]; z <= b[i].hi[2]; z++) {
                        double c = g->count[r << 10 | y << 5 | z];
                        s[0] += r * c, s[1] += y * c, s[2] += z * c, w += c;
                    }
            for (int k = 0; k < 3; k++) g->pal[i][k] = w ? CLAMP((int)lrint(s[k] / w * 255 / 31), 0, 255) : 0;
        }
        g->n = n;
        memset(g->near, 255, sizeof(g->near));
    }
    g->none = g->clear ? g->n++ : -1;
    for (g->bits = 1; 1 << g->bits < g->n; g->bits++) {}
    g->ready = true;
}

static int gif_near(struct gifout *g, int r, int y, int b) {
    int k = (r >> 3) << 10 | (y >> 3) << 5 | b >> 3, best = 0;
    if (g->near[k] != 0xFFFF) return g->near[k];
    long d = LONG_MAX;
    r = (r >> 3) * 255 / 31, y = (y >> 3) * 255 / 31, b = (b >> 3) * 255 / 31;
    for (int i = 0; i < g->n; i++) {
        if (i == g->none) continue;
        long e = 3L * (r - g->pal[i][0]) * (r - g->pal[i][0]) + 5L * (y - g->pal[i][1]) * (y - g->pal[i][1]) +
            2L * (b - g->pal[i][2]) * (b - g->pal[i][2]);
        if (e < d) d = e, best = i;
    }
    return g->near[k] = best;
}

static void gif_code(struct pixout *p, int c) {
    struct gifout *g = p->more;
    g->acc |= (u32)c << g->nb, g->nb += g->width;
    while (g->nb >= 8) {
        g->sub[++g->sub[0]] = g->acc, g->acc >>= 8, g->nb -= 8;
        if (g->sub[0] == 255) put(p, g->sub, 256), g->sub[0] = 0;
    }
}

static void gif_begin(struct gifout *g, int bits) {
    memset(g->key, 0, sizeof(g->key));
    g->next = (1 << bits) + 2, g->width = bits + 1;
}

static void gif_index(struct pixout *p, int i) {
    struct gifout *g = p->more;
    int bits = MAX(g->bits, 2);
    if (g->cur < 0) {
        g->cur = i;
        return;
    }
    u32 k = ((u32)g->cur << 8 | i) + 1, h = (k * 2654435761u) >> 19;
    while (g->key[h] && g->key[h] != k) h = (h + 1) & 8191;
    if (g->key[h]) {
        g->cur = g->code[h];
        return;
    }
    gif_code(p, g->cur);
    if (g->next < 4096) {
        g->key[h] = k, g->code[h] = g->next++;
        if (g->next - 1 == 1 << g->width && g->width < 12) g->width++;
    } else gif_code(p, 1 << bits), gif_begin(g, bits);
    g->cur = i;
}

static bool gif_row(struct pixout *p, const u32 *s) {
    struct gifout *g = p->more;
    u8 *q = p->row;
    plain(p, s, q);
    if (!p->pass) {
        for (int x = 0; x < p->w; x++, q += p->ch) {
            if (p->ch == 4 && q[3] < 128) {
                g->clear = true;
                continue;
            }
            g->count[(q[0] >> 3) << 10 | (q[1] >> 3) << 5 | q[2] >> 3]++;
            if (g->many) continue;
            u32 c = q[0] << 16 | q[1] << 8 | q[2];
            int k = gif_slot(g, c);
            if (g->exact[k]) continue;
            if (g->nex == 255) g->many = true;
            else g->exact[k] = c | 0xFF000000, g->nex++;
        }
        return true;
    }
    if (!g->ready) {
        gif_palette(g);
        u8 h[13] = "GIF89a";
        int bits = MAX(g->bits, 2);
        le16(h + 6, p->w), le16(h + 8, p->h), h[10] = 0xF0 | (g->bits - 1), h[11] = MAX(g->none, 0), put(p, h, 13);
        for (int i = 0; i < 1 << g->bits; i++) put(p, g->pal[i], 3);
        if (g->none >= 0) {
            u8 c[8] = { 0x21, 0xF9, 4, 1, 0, 0, g->none, 0 };
            put(p, c, 8);
        }
        u8 d[10] = { 0x2C };
        le16(d + 5, p->w), le16(d + 7, p->h), put(p, d, 10), put1(p, bits);
        gif_begin(g, bits), g->cur = -1;
        gif_code(p, 1 << bits);
    }
    int *e = g->err[p->y & 1], *f = g->err[!(p->y & 1)];  // Floyd and Steinberg
    memset(f, 0, (size_t)(p->w + 2) * 3 * sizeof(int));
    for (int x = 0; x < p->w; x++, q += p->ch) {
        if (p->ch == 4 && q[3] < 128) {
            gif_index(p, g->none);
            continue;
        }
        if (!g->many) {
            gif_index(p, g->place[gif_slot(g, q[0] << 16 | q[1] << 8 | q[2])]);
            continue;
        }
        int v[3];
        for (int k = 0; k < 3; k++) v[k] = CLAMP(q[k] + (e[(x + 1) * 3 + k] + 8) / 16, 0, 255);
        int i = gif_near(g, v[0], v[1], v[2]);
        for (int k = 0; k < 3; k++) {
            int d = CLAMP(v[k] - g->pal[i][k], -40, 40);
            e[(x + 2) * 3 + k] += d * 7, f[x * 3 + k] += d * 3, f[(x + 1) * 3 + k] += d * 5, f[(x + 2) * 3 + k] += d;
        }
        gif_index(p, i);
    }
    return true;
}

static void gif_end(struct pixout *p) {
    struct gifout *g = p->more;
    int bits = MAX(g->bits, 2);
    gif_code(p, g->cur);
    if (g->next < 4096 && g->next == 1 << g->width && g->width < 12) g->width++;
    gif_code(p, (1 << bits) + 1);
    if (g->nb) g->sub[++g->sub[0]] = g->acc;
    if (g->sub[0]) put(p, g->sub, g->sub[0] + 1);
    put1(p, 0), put1(p, 0x3B);
}

static void gif_drop(struct pixout *p) {
    struct gifout *g = p->more;
    if (g) free(g->err[0]), free(g->err[1]), free(g);
}

static bool gif_start(struct pixout *p) {
    if (p->w > 65535 || p->h > 65535) return false;
    struct gifout *g = p->more = calloc(1, sizeof(*g));
    p->drop = gif_drop, p->rows = gif_row, p->end = gif_end, p->passes = 2, p->ch = p->how.alpha ? 4 : 3;
    if (!g) return false;
    for (int i = 0; i < 2; i++) g->err[i] = calloc(p->w + 3, 3 * sizeof(int));
    p->row = malloc((size_t)p->w * 4);
    return g->err[0] && g->err[1] && p->row;
}

// ---- WebP
// -------------------------------------------------------------------------------------------------------------------------
struct webpout {
    WebPPicture pic;
    WebPConfig cfg;
    u32 *sum;   // red, green, blue of 2 x 2 pixels
    u8 *apart;  // how opaque they are
};

static int webp_write(const u8 *d, size_t n, const WebPPicture *w) {
    struct pixout *p = w->custom_ptr;
    put(p, d, n);
    return !p->err;
}

static bool webp_row(struct pixout *p, const u32 *s) {
    struct webpout *z = p->more;
    WebPPicture *w = &z->pic;
    plain(p, s, p->row);
    const u8 *q = p->row;
    if (w->use_argb) {
        u32 *o = w->argb + (size_t)p->y * w->argb_stride;
        for (int x = 0; x < p->w; x++, q += p->ch)
            o[x] = (p->ch == 4 ? (u32)q[3] << 24 : 0xFF000000) | q[0] << 16 | q[1] << 8 | q[2];
        return true;
    }
    u8 *y = w->y + (size_t)p->y * w->y_stride, *a = w->a ? w->a + (size_t)p->y * w->a_stride : NULL;
    if (!a && p->ch == 4)  // only when it is needed
        for (int x = 0; x < p->w && !a; x++)
            if (q[x * 4 + 3] < 255) {
                if (!(z->apart = malloc((size_t)p->w * p->h))) return p->err = ENOMEM, false;
                memset(z->apart, 255, (size_t)p->w * p->h);
                w->a = z->apart, w->a_stride = p->w, w->colorspace = WEBP_YUV420A, a = w->a + (size_t)p->y * p->w;
            }
    if (!(p->y & 1)) memset(z->sum, 0, (size_t)(p->w + 1) / 2 * 16);
    for (int x = 0; x < p->w; x++, q += p->ch) {
        y[x] = (16839 * q[0] + 33059 * q[1] + 6420 * q[2] + 32768 + (16 << 16)) >> 16;
        if (a) a[x] = q[3];
        u32 *t = z->sum + (x >> 1) * 4;
        t[0] += q[0], t[1] += q[1], t[2] += q[2], t[3]++;
    }
    if ((p->y & 1) || p->y + 1 == p->h)
        for (int x = 0; x < (p->w + 1) / 2; x++) {
            u32 *t = z->sum + x * 4;
            int r = t[0] * 4 / t[3], g = t[1] * 4 / t[3], b = t[2] * 4 / t[3];
            w->u[(size_t)(p->y >> 1) * w->uv_stride + x] =
                CLAMP((-9719 * r - 19081 * g + 28800 * b + (1 << 17) + (128 << 18)) >> 18, 0, 255);
            w->v[(size_t)(p->y >> 1) * w->uv_stride + x] =
                CLAMP((28800 * r - 24116 * g - 4684 * b + (1 << 17) + (128 << 18)) >> 18, 0, 255);
        }
    return true;
}

static void webp_end(struct pixout *p) {
    struct webpout *z = p->more;
    if (!WebPEncode(&z->cfg, &z->pic) && !p->err) p->err = ENOMEM;
}

static void webp_drop(struct pixout *p) {
    struct webpout *z = p->more;
    if (z) z->pic.a = NULL, WebPPictureFree(&z->pic), free(z->apart), free(z->sum), free(z);
}

static bool webp_start(struct pixout *p) {
    struct webpout *z = p->more = calloc(1, sizeof(*z));
    p->drop = webp_drop;
    if (!z || p->w > WEBP_MAX_DIMENSION || p->h > WEBP_MAX_DIMENSION || !WebPConfigInit(&z->cfg) ||
        !WebPPictureInit(&z->pic))
        return false;
    int q = p->how.quality ? p->how.quality : 82;
    if (q >= 100) WebPConfigLosslessPreset(&z->cfg, 3);  // exactly as it is
    else z->cfg.quality = q, z->cfg.method = 4;
    z->cfg.low_memory = 1;
    p->ch = p->how.alpha ? 4 : 3, p->rows = webp_row, p->end = webp_end;
    z->pic.use_argb = q >= 100, z->pic.width = p->w, z->pic.height = p->h, z->pic.colorspace = WEBP_YUV420;
    z->pic.writer = webp_write, z->pic.custom_ptr = p;
    z->sum = malloc((size_t)(p->w + 1) / 2 * 16), p->row = malloc((size_t)p->w * 4);
    return z->sum && p->row && WebPPictureAlloc(&z->pic);
}

// ---- Windows icons: the usual sizes, each a small PNG file
// --------------------------------------------------------------------------
static bool ico_row(struct pixout *p, const u32 *s) {
    struct image *m = p->more;
    int x = (m->w - p->w) / 2, y = (m->h - p->h) / 2 + p->y;  // in the middle of a square
    memcpy(m->px + (size_t)y * m->w + x, s, (size_t)p->w * 4);
    return true;
}

static void png_chunk(u8 **o, const char *name, const u8 *b, u32 n) {
    be32(*o, n), memcpy(*o + 4, name, 4), memmove(*o + 8, b, n);
    be32(*o + 8 + n, mz_crc32(MZ_CRC32_INIT, *o + 4, n + 4)), *o += 12 + n;
}

static u8 *small_png(const struct image *m, u32 *n) {
    size_t row = (size_t)m->w * 4 + 1;
    u8 *raw = malloc(row * m->h), h[13] = { 0 };
    struct pixout q = { .w = m->w, .h = m->h, .ch = 4 };
    for (int y = 0; y < m->h; y++) raw[row * y] = 0, plain(&q, m->px + (size_t)y * m->w, raw + row * y + 1);
    mz_ulong l = mz_compressBound(row * m->h);
    u8 *z = malloc(l), *o = malloc(l + 100), *e = o + 8;
    mz_compress2(z, &l, raw, row * m->h, 9);
    memcpy(o, "\x89PNG\r\n\x1a\n", 8);
    be32(h, m->w), be32(h + 4, m->h), h[8] = 8, h[9] = 6;
    png_chunk(&e, "IHDR", h, 13), png_chunk(&e, "IDAT", z, l), png_chunk(&e, "IEND", h, 0);
    free(raw), free(z);
    *n = e - o;
    return o;
}

static void ico_end(struct pixout *p) {
    static const int SIZE[] = { 256, 128, 64, 48, 32, 24, 16 };
    const struct image *m = p->more;
    u8 *d[8], h[16] = { 0, 0, 1 };
    u32 len[8], at;
    int s[8], n = 0;
    if (m->w != 256 && m->w != 128 && m->w != 64 && m->w != 48 && m->w != 32 && m->w != 24 && m->w != 16)
        s[n] = m->w, d[n] = small_png(m, &len[n]), n++;
    for (int i = 0; i < LEN(SIZE); i++) {
        if (SIZE[i] > m->w) continue;
        struct image *k = image_scaled(m, SIZE[i], SIZE[i]);
        s[n] = SIZE[i], d[n] = small_png(k, &len[n]), n++;
        image_free(k);
    }
    h[4] = n, put(p, h, 6);
    at = 6 + 16 * n;
    for (int i = 0; i < n; i++) {
        u8 e[16] = { s[i], s[i], 0, 0, 1, 0, 32, 0 };
        le32(e + 8, len[i]), le32(e + 12, at), put(p, e, 16), at += len[i];
    }
    for (int i = 0; i < n; i++) put(p, d[i], len[i]), free(d[i]);
}

static void ico_drop(struct pixout *p) { image_free(p->more); }

static bool ico_start(struct pixout *p) {
    p->drop = ico_drop, p->rows = ico_row, p->end = ico_end;
    if (p->w > 256 || p->h > 256) return false;
    int n = MAX(MAX(p->w, p->h), 16);
    return (p->more = image_new(n, n)) != NULL;
}

// ---- all of them
// -------------------------------------------------------------------------------------------------------------
static bool (*const START[NPO])(struct pixout *) = { [PO_PNG] = png_start,
    [PO_JPEG] = jpeg_start,
    [PO_BMP] = bmp_start,
    [PO_TGA] = tga_start,
    [PO_PPM] = ppm_start,
    [PO_QOI] = qoi_start,
    [PO_TIFF] = tiff_start,
    [PO_GIF] = gif_start,
    [PO_WEBP] = webp_start,
    [PO_ICO] = ico_start };

bool po_can(int k) { return k >= 0 && k < NPO && START[k]; }

struct pixout *po_open(const char *path, int kind, int w, int h, const struct pohow *how, char *err, int n) {
    if (kind == PO_ICO && (w > 256 || h > 256)) return snprintf(err, n, "An icon has 256 x 256 pixels at most"), NULL;
    if (!po_can(kind) || w < 1 || h < 1 || (kind == PO_JPEG && (w > 65500 || h > 65500)))
        return snprintf(err, n, "%s",
                   !po_can(kind) ? "This kind of picture cannot be written" : "This size does not fit into the file"),
               NULL;
    struct pixout *p = calloc(1, sizeof(*p));
    if (!p || !(p->buf = malloc(BUF))) abort();
    p->kind = kind, p->w = w, p->h = h, p->passes = 1;
    if (how) p->how = *how;
    char real[PATH_MAX];
    snprintf(p->path, sizeof(p->path), "%s", realpath(path, real) ? real : path);
    snprintf(p->part, sizeof(p->part), "%.4000s.%d.part", p->path, getpid());
    p->fd = open(p->part, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0644);
    bool ok = p->fd >= 0;
    if (!ok) snprintf(err, n, "%s", strerror(errno));
    else if (!START[kind](p))
        snprintf(err, n, "There is not enough memory, or the picture is too large for this kind of file"), ok = false;
    if (ok) return p;
    po_close(p, false, NULL, 0);
    return NULL;
}

int po_passes(const struct pixout *p) { return p->passes; }

bool po_rows(struct pixout *p, const u32 *px, int rows, int stride) {
    for (int i = 0; i < rows && !p->err; i++) {
        if (p->y >= p->h) break;
        p->rows(p, px + (size_t)i * stride);
        if (++p->y == p->h && p->pass + 1 < p->passes) p->y = 0, p->pass++;
    }
    return !p->err;
}

bool po_close(struct pixout *p, bool keep, char *err, int n) {
    struct stat s;
    bool ok = keep && p->y == p->h && !p->err;
    if (ok && p->end) p->end(p);
    if (ok) flush_(p);
    ok = ok && !p->err;
    if (p->zon) mz_deflateEnd(&p->z);
    if (p->fd >= 0) {
        if (ok && !stat(p->path, &s)) fchmod(p->fd, s.st_mode & 0777);
        if (close(p->fd) && ok) p->err = errno, ok = false;
        if (ok && rename(p->part, p->path)) p->err = errno, ok = false;
        if (!ok) unlink(p->part);
    }
    if (!ok && err) snprintf(err, n, "%s", p->err ? strerror(p->err) : "The picture is not complete");
    if (p->drop) p->drop(p);
    if (p->kind == PO_PNG) {  // four rows in one piece, in any order
        u8 *a = p->row;
        if (p->old && p->old < a) a = p->old;
        if (p->best && p->best < a) a = p->best;
        if (p->try_ && p->try_ < a) a = p->try_;
        free(a);
    } else free(p->row);
    free(p->pl[0]), free(p->zout), free(p->buf), free(p);
    return ok;
}
