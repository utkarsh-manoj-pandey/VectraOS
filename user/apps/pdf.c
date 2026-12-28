// SPDX-License-Identifier: GPL-3.0-or-later
#include "pdf.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "web.h"

enum { UNIT = 20 };  // canvas pixels per point

struct pfont {
    bool used;
    u32 *cp;
    int nglyph;
    u8 *on;
    int obj;
};

struct ppic {
    u64 hash;
    int w, h, obj, turn;
};

struct pannot {
    int page;
    struct rect r;
    char *url;
    int to;
    float y;
};

struct pmark {
    int page, level;
    char *title;
    float y;
};

struct pshade {
    color a, b;
    float g[4];
};

struct ppage {
    float w, h;
    struct str s;
    int obj, body;
};

struct pdf {
    struct sink sink;
    struct canvas c;
    char title[256];
    struct ppage *pg;
    int npg;
    struct pfont font[NFONTS];
    struct ppic *pic;
    int npic;
    struct pannot *an;
    int nan;
    struct pmark *mk;
    int nmk;
    struct pshade *sh;
    int nsh;
    bool alpha[256];
    // graphics state of the page
    struct box clip;
    bool clipped;
    color fc, sc;
    int fa, sa;
    float lw;
    // a line of text that is being written; tx = where the next glyph would land
    bool intext, inrun;
    int tf;
    float tsize, tbase, tx;
    // what is finished goes to the file at once, when it is known
    struct str out;
    size_t gone;  // so much of it
    int fd;
    char *tmp;
    bool failed;
    size_t *off;
    int nobj;
};

static struct ppage *page(struct pdf *d) { return &d->pg[d->npg - 1]; }

static void num(struct str *o, float v) {
    char b[32];
    int n = snprintf(b, sizeof(b), "%.2f", v);
    while (n > 1 && b[n - 1] == '0') n--;
    if (b[n - 1] == '.') n--;
    if (n == 2 && !memcmp(b, "-0", 2)) {
        put(o, "0 ", 2);
        return;
    }
    b[n++] = ' ';
    put(o, b, n);
}

static void nums(struct str *o, const float *v, int n) {
    for (int i = 0; i < n; i++) num(o, v[i]);
}

static void end_text(struct pdf *d) {
    struct str *o = &page(d)->s;
    if (d->inrun) put(o, ">]TJ\n", -1);
    if (d->intext) put(o, "ET\n", -1);
    d->inrun = d->intext = false;
}

static void state(struct pdf *d) {
    d->fc = d->sc = 0;
    d->fa = d->sa = 255;
    d->lw = -1;
}

static void set_clip(struct pdf *d, struct canvas *c) {
    if (d->clipped && !memcmp(&d->clip, &c->clip, sizeof(d->clip))) return;
    end_text(d);
    struct str *o = &page(d)->s;
    if (d->clipped) put(o, "Q\n", 2);
    put(o, "q\n", 2);
    state(d);
    d->clip = c->clip;
    d->clipped = true;
    putf(o, "%d %d %d %d re W n\n", c->clip.x0, c->clip.y0, c->clip.x1 - c->clip.x0, c->clip.y1 - c->clip.y0);
}

static void rgb(struct str *o, color c, const char *op) {
    float v[3] = { (c >> 16 & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c & 255) / 255.0f };
    for (int i = 0; i < 3; i++) {
        char b[16];
        int n = snprintf(b, sizeof(b), "%.3f", v[i]);
        while (n > 1 && b[n - 1] == '0') n--;
        if (b[n - 1] == '.') n--;
        b[n++] = ' ';
        put(o, b, n);
    }
    put(o, op, -1);
}

static void fill_with(struct pdf *d, color c) {
    struct str *o = &page(d)->s;
    int a = c >> 24;
    if (a != d->fa) {
        putf(o, "/G%d gs\n", a);
        d->alpha[a] = true;
        d->fa = d->sa = a;
    }
    if ((c | 0xFF000000) != d->fc) {
        rgb(o, c, "rg\n");
        d->fc = c | 0xFF000000;
    }
}

static void points(struct str *o, const float *p, int n, const int *sub, int nsub, bool close) {
    for (int i = 0; i < nsub; i++) {
        int from = sub[i], to = i + 1 < nsub ? sub[i + 1] : n;
        for (int k = from; k < to; k++) {
            nums(o, p + k * 2, 2);
            put(o, k == from ? "m " : "l ", 2);
        }
        if (close && to > from) put(o, "h ", 2);
    }
}

static bool seen(struct canvas *c) { return c->clip.x1 > c->clip.x0 && c->clip.y1 > c->clip.y0; }

static void on_path(struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int nsub, color a, color b,
    const float *grad, bool eo) {
    struct pdf *d = (void *)k;
    if (!(a >> 24) || !seen(c)) return;
    set_clip(d, c);
    end_text(d);
    struct str *o = &page(d)->s;
    if (grad) {
        d->sh = realloc(d->sh, (d->nsh + 1) * sizeof(*d->sh));
        d->sh[d->nsh] = (struct pshade){ a, b, { grad[0], grad[1], grad[2], grad[3] } };
        fill_with(d, a);
        put(o, "q ", 2);
        points(o, p, n, sub, nsub, true);
        putf(o, "%s n /S%d sh Q\n", eo ? "W*" : "W", d->nsh++);
        return;
    }
    fill_with(d, a);
    points(o, p, n, sub, nsub, true);
    put(o, eo ? "f*\n" : "f\n", -1);
}

static void on_stroke(
    struct sink *k, struct canvas *c, const float *p, int n, const int *sub, int nsub, float width, color col) {
    struct pdf *d = (void *)k;
    if (!(col >> 24) || !seen(c)) return;
    set_clip(d, c);
    end_text(d);
    struct str *o = &page(d)->s;
    int a = col >> 24;
    if (a != d->sa) {
        putf(o, "/G%d gs\n", a);
        d->alpha[a] = true;
        d->fa = d->sa = a;
    }
    if ((col | 0xFF000000) != d->sc) {
        rgb(o, col, "RG\n");
        d->sc = col | 0xFF000000;
    }
    if (width != d->lw) {
        num(o, width);
        put(o, "w\n", 2);
        d->lw = width;
    }
    points(o, p, n, sub, nsub, false);
    put(o, "S\n", 2);
}

static u16 be16(const u8 *p) { return p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return (u32)be16(p) << 16 | be16(p + 2); }

static const u8 *table(const u8 *f, size_t n, const char *tag, size_t *len) {
    int k = n > 12 ? be16(f + 4) : 0;
    for (int i = 0; i < k && 12 + (i + 1) * 16u <= n; i++) {
        const u8 *e = f + 12 + i * 16;
        u32 at = be32(e + 8), l = be32(e + 12);
        if (!memcmp(e, tag, 4) && at <= n && l <= n - at) {
            *len = l;
            return f + at;
        }
    }
    *len = 0;
    return NULL;
}

static float width_of(int font, int g) {  // in thousandths of the font size
    static struct {
        const u8 *hmtx;
        int n;
        float k;
    } W[NFONTS];
    if (!W[font].hmtx) {
        size_t n, l;
        const u8 *f = font_data(font, &n), *h = f ? table(f, n, "hhea", &l) : NULL,
                 *e = f ? table(f, n, "head", &l) : NULL;
        if (!h || !e) return 500;
        W[font].n = be16(h + 34);
        W[font].k = 1000.0f / be16(e + 18);
        W[font].hmtx = table(f, n, "hmtx", &l);
    }
    return be16(W[font].hmtx + MIN(g, W[font].n - 1) * 4) * W[font].k;
}

static void on_glyph(
    struct sink *k, struct canvas *c, int font, float size, float x, float base, int g, u32 cp, color col) {
    struct pdf *d = (void *)k;
    if (!(col >> 24) || !seen(c) || base < c->clip.y0 - size || base > c->clip.y1 + size) return;
    struct pfont *f = &d->font[font];
    if (!f->used) {
        size_t n, l;
        const u8 *t = font_data(font, &n), *m = t ? table(t, n, "maxp", &l) : NULL;
        if (!m) return;
        f->used = true;
        f->nglyph = be16(m + 4);
        f->cp = calloc(f->nglyph, 4);
        f->on = calloc(f->nglyph, 1);
    }
    if (g < 0 || g >= f->nglyph) return;
    f->on[g] = 1;
    if (!f->cp[g]) f->cp[g] = cp;
    set_clip(d, c);
    struct str *o = &page(d)->s;
    int a = col >> 24;
    if (d->intext && (a != d->fa || (col | 0xFF000000) != d->fc)) {
        if (d->inrun) put(o, ">]TJ\n", -1);
        d->inrun = false;
    }
    if (!d->intext) {
        put(o, "BT\n", 3);
        d->intext = true;
        d->tf = -1;
    }
    if (!d->inrun) fill_with(d, col);
    if (d->tf != font || d->tsize != size) {
        if (d->inrun) put(o, ">]TJ\n", -1);
        d->inrun = false;
        if (d->tf != font) putf(o, "/F%d 1 Tf\n", font);
        d->tf = font;
        d->tsize = size;
        d->tbase = 1e9f;
    }
    if (d->tbase != base || !d->inrun || fabsf(x - d->tx) > size * 20) {
        if (d->inrun) put(o, ">]TJ\n", -1);
        num(o, size);
        put(o, "0 0 ", 4);
        num(o, -size);
        num(o, x);
        num(o, base);
        put(o, "Tm[<", -1);
        d->inrun = true;
        d->tbase = base;
        d->tx = x;
    }
    float off = (d->tx - x) / size * 1000;
    if (fabsf(off) >= 2) {
        putf(o, ">%.0f<", off);
        d->tx = x;
    }
    putf(o, "%04X", g);
    d->tx += width_of(font, g) * size / 1000;
}

// ---- objects of the file ------------------------------------------------------------------------
static void deflated(struct str *o, const void *p, size_t n) {
    size_t m = 0;
    void *z = tdefl_compress_mem_to_heap(p, n, &m, TDEFL_WRITE_ZLIB_HEADER | 256);
    if (z) put(o, z, m);
    mz_free(z);
}

static void flush(struct pdf *d, bool all) {
    if (d->fd < 0 || (!all && d->out.n < 128 << 10)) return;
    for (size_t o = 0; o < d->out.n && !d->failed;) {
        ssize_t r = write(d->fd, d->out.b + o, d->out.n - o);
        if (r <= 0 && errno != EINTR) d->failed = true;
        if (r > 0) o += r;
    }
    d->gone += d->out.n, d->out.n = 0;
    if (d->out.cap > 512 << 10) free(d->out.b), d->out = (struct str){ 0 };
}

// a number for an object that comes later
static int obj(struct pdf *d) {
    d->off = realloc(d->off, (d->nobj + 2) * sizeof(*d->off));
    d->off[++d->nobj] = 0;
    return d->nobj;
}

static void begin(struct pdf *d, int n) {
    flush(d, false);
    d->off[n] = d->gone + d->out.n;
    putf(&d->out, "%d 0 obj\n", n);
}

static void stream(struct pdf *d, int n, const char *dict, const void *s, size_t len, bool pack) {
    struct str z = { 0 };
    if (pack) deflated(&z, len ? s : "", len), s = z.b, len = z.n;
    begin(d, n);
    putf(&d->out, "<<%s%s/Length %zu>>stream\n", dict, pack ? "/Filter/FlateDecode" : "", len);
    if (len) put(&d->out, s, len);
    put(&d->out, "\nendstream\nendobj\n", -1);
    free(z.b);
    flush(d, false);
}

// ---- pictures -----------------------------------------------------------------------------------
static mz_bool to_str(const void *b, int n, void *o) { return put(o, b, n), true; }
static mz_bool to_file(const void *b, int n, void *d) {
    return put(&((struct pdf *)d)->out, b, n), flush(d, false), true;
}

// a picture that comes row by row: the opacity into *mask when there is any, or the colours into the file
static bool rows_out(struct pdf *d, const void *data, size_t n, struct str *mask, bool *clear_) {
    struct pixin *j = pixin_open(data, n, 1);
    tdefl_compressor *z = malloc(sizeof(*z));
    int w = j ? pixin_w(j) : 0, h = j ? pixin_h(j) : 0;
    u32 *row = malloc((size_t)w * 4 + 16);
    u8 *b = malloc((size_t)w * 3 + 16);
    bool ok = j && z && row && b;
    if (ok) tdefl_init(z, mask ? to_str : to_file, mask ? (void *)mask : d, TDEFL_WRITE_ZLIB_HEADER | 128);
    for (int y = 0; y < h && ok; y++) {
        if (!pixin_row(j, row)) memset(row, 0xFF, (size_t)w * 4);
        for (int x = 0; x < w; x++) {
            u32 v = row[x], al = v >> 24;
            if (mask) {
                b[x] = al;
                if (al != 255) *clear_ = true;
            } else
                for (int k = 0; k < 3; k++)
                    b[x * 3 + k] = al == 255 ? v >> (16 - k * 8)
                        : al                 ? MIN(255, (v >> (16 - k * 8) & 255) * 255 / al)
                                             : 255;
        }
        tdefl_compress_buffer(z, b, mask ? w : (size_t)w * 3, TDEFL_NO_FLUSH);
    }
    if (ok) tdefl_compress_buffer(z, "", 0, TDEFL_FINISH);
    free(z), free(row), free(b);
    pixin_close(j);
    return ok;
}

#define PICTURE "/Type/XObject/Subtype/Image/Width %d/Height %d"

static bool jpeg_out(struct pdf *d, struct ppic *p, const u8 *s, size_t n) {  // as it is
    int comps = 0;
    bool adobe = false;
    for (size_t i = 2; n > 4 && s[0] == 0xFF && s[1] == 0xD8 && i + 9 < n && s[i] == 0xFF;) {
        int t = s[i + 1], l = be16(s + i + 2);
        if (t == 0xFF) {
            i++;
            continue;
        }
        if (t == 0xEE && l >= 14 && i + 16 < n && !memcmp(s + i + 4, "Adobe", 5)) adobe = true;
        if (t == 0xC0 || t == 0xC1 || t == 0xC2) {
            if (s[i + 4] != 8) return false;
            comps = s[i + 9], p->h = be16(s + i + 5), p->w = be16(s + i + 7);
        } else if ((t >= 0xC3 && t <= 0xCF && t != 0xC4 && t != 0xC8 && t != 0xCC) || t == 0xDA || t == 0xD9) break;
        i += 2 + l;
    }
    if ((comps != 1 && comps != 3 && comps != 4) || !p->w || !p->h) return false;
    char x[300];
    snprintf(x, sizeof(x), PICTURE "/ColorSpace/Device%s/BitsPerComponent 8/Interpolate true/Filter/DCTDecode%s", p->w,
        p->h,
        comps == 1       ? "Gray"
            : comps == 3 ? "RGB"
                         : "CMYK",
        comps == 4 && adobe ? "/Decode[1 0 1 0 1 0 1 0]" : "");
    stream(d, p->obj, x, s, n, false);
    struct pixin *j = pixin_open(s, n, 8);
    p->turn = j ? pixin_turn(j) : 1;
    pixin_close(j);
    return true;
}

static bool png_out(
    struct pdf *d, struct ppic *p, const u8 *s, size_t n) {  // without opacity: the packed rows as they are
    if (n < 60 || memcmp(s, "\x89PNG\r\n\x1a\n", 8) || memcmp(s + 12, "IHDR", 4)) return false;
    p->w = be32(s + 16), p->h = be32(s + 20);
    int bits = s[24], kind = s[25];
    if (s[28] || (kind != 0 && kind != 2 && kind != 3) || p->w < 1 || p->h < 1 || p->w > 60000 || p->h > 60000)
        return false;
    const u8 *pal = NULL;
    size_t npal = 0, len = 0;
    for (size_t i = 8; i + 12 <= n;) {
        size_t l = be32(s + i);
        if (l > n - i - 12) return false;
        if (!memcmp(s + i + 4, "tRNS", 4)) return false;
        if (!memcmp(s + i + 4, "PLTE", 4)) pal = s + i + 8, npal = MIN(l / 3, 256);
        if (!memcmp(s + i + 4, "IDAT", 4)) len += l;
        i += l + 12;
    }
    if (!len || (kind == 3 && !npal)) return false;
    struct str *o = &d->out;
    begin(d, p->obj);
    putf(o, "<<" PICTURE "/BitsPerComponent %d/Interpolate true/ColorSpace", p->w, p->h, bits);
    if (kind == 3) {
        putf(o, "[/Indexed/DeviceRGB %zu<", npal - 1);
        for (size_t i = 0; i < npal * 3; i++) putf(o, "%02X", pal[i]);
        put(o, ">]", 2);
    } else put(o, kind ? "/DeviceRGB" : "/DeviceGray", -1);
    putf(o,
        "/Filter/FlateDecode/DecodeParms<</Predictor 15/Colors %d/BitsPerComponent %d/Columns %d>>/Length %zu>>stream\n",
        kind == 2 ? 3 : 1, bits, p->w, len);
    for (size_t i = 8; i + 12 <= n;) {
        size_t l = be32(s + i);
        if (!memcmp(s + i + 4, "IDAT", 4)) put(o, (const char *)s + i + 8, l), flush(d, false);
        i += l + 12;
    }
    put(o, "\nendstream\nendobj\n", -1);
    return true;
}

static bool file_out(struct pdf *d, struct ppic *p, const u8 *s, size_t n) {  // another PNG picture: in all its pixels
    struct str mask = { 0 };
    bool clear_ = false;
    if (n < 60 || memcmp(s, "\x89PNG", 4) || !image_size(s, n, &p->w, &p->h) || !rows_out(d, s, n, &mask, &clear_))
        return free(mask.b), false;
    int m = 0, len = obj(d);
    if (clear_) {
        char x[200];
        m = obj(d);
        snprintf(x, sizeof(x), PICTURE "/ColorSpace/DeviceGray/BitsPerComponent 8/Filter/FlateDecode", p->w, p->h);
        stream(d, m, x, mask.b, mask.n, false);
    }
    free(mask.b);
    begin(d, p->obj);
    putf(&d->out,
        "<<" PICTURE "/ColorSpace/DeviceRGB/BitsPerComponent 8/Interpolate true/Filter/FlateDecode/Length %d 0 R", p->w,
        p->h, len);
    if (m) putf(&d->out, "/SMask %d 0 R", m);
    put(&d->out, ">>stream\n", -1);
    size_t from = d->gone + d->out.n;
    rows_out(d, s, n, NULL, NULL);
    size_t l = d->gone + d->out.n - from;
    put(&d->out, "\nendstream\nendobj\n", -1);
    begin(d, len);
    putf(&d->out, "%zu\nendobj\n", l);
    return true;
}

static void pixels_out(struct pdf *d, struct ppic *p, const struct image *m) {
    struct image *own = NULL, none = { .w = 1, .h = 1, .px = &(u32){ 0xFFC0C4CC } };
    if (!m->px) m = (own = image_decode_most(m->src, m->srcn, 6e6f, NULL, NULL)) ? own : &none;
    size_t n = (size_t)m->w * m->h;
    struct str data = { 0 }, mask = { 0 };
    p->w = m->w, p->h = m->h;
    u8 *b = malloc(n * 3), *a = malloc(n);
    bool clear_ = false, jpeg = false;
    if (!b || !a) abort();
    for (size_t q = 0; q < n; q++) {
        u32 v = m->px[q], al = v >> 24;
        a[q] = al;
        if (al != 255) clear_ = true;
        for (int s = 0; s < 3; s++) {
            u32 x = v >> (16 - s * 8) & 255;
            b[q * 3 + s] = al ? MIN(255, x * 255 / al) : 255;
        }
    }
    deflated(&data, b, n * 3);
    if (clear_) deflated(&mask, a, n);
    free(a), free(b);
    if (data.n > n && !clear_) {
        struct str j = { 0 };
        j.b = image_jpeg(m, 88, &j.n);
        if (j.n && j.n < data.n) free(data.b), data = j, jpeg = true;
        else free(j.b);
    }
    char x[300], y[32] = "";
    if (mask.n) {
        int k = obj(d);
        snprintf(x, sizeof(x), PICTURE "/ColorSpace/DeviceGray/BitsPerComponent 8/Filter/FlateDecode", p->w, p->h);
        stream(d, k, x, mask.b, mask.n, false);
        snprintf(y, sizeof(y), "/SMask %d 0 R", k);
    }
    snprintf(x, sizeof(x), PICTURE "/ColorSpace/DeviceRGB/BitsPerComponent 8/Interpolate true/Filter/%s%s", p->w, p->h,
        jpeg ? "DCTDecode" : "FlateDecode", y);
    stream(d, p->obj, x, data.b, data.n, false);
    free(data.b), free(mask.b);
    image_free(own);
}

static void on_placed(
    struct sink *k, struct canvas *c, const struct image *m, const float *at, const float *part, float alpha_) {
    struct pdf *d = (void *)k;
    if (!seen(c)) return;
    u64 h = 14695981039346656037ull;
    if (m->src)
        for (size_t i = 0; i < m->srcn; i += 1 + m->srcn / 20000) h = (h ^ m->src[i]) * 1099511628211ull;
    else {
        size_t n = (size_t)m->w * m->h;
        for (size_t i = 0; i < n; i += 1 + n / 20000) h = (h ^ m->px[i]) * 1099511628211ull;
    }
    h = (h ^ (m->src ? m->srcn : (u64)m->w << 32 | m->h)) * 1099511628211ull;
    int i = 0;
    while (i < d->npic && d->pic[i].hash != h) i++;
    if (i == d->npic) {
        d->pic = realloc(d->pic, (d->npic + 1) * sizeof(*d->pic));
        struct ppic *p = &d->pic[d->npic++];
        *p = (struct ppic){ .hash = h, .turn = 1, .obj = obj(d) };
        if (!m->src ||
            (!jpeg_out(d, p, m->src, m->srcn) && !png_out(d, p, m->src, m->srcn) && !file_out(d, p, m->src, m->srcn)))
            pixels_out(d, p, m);
    }
    set_clip(d, c);
    end_text(d);
    struct str *o = &page(d)->s;
    int a = (int)(clampf(alpha_, 0, 1) * 255 + 0.5f);
    if (a != d->fa) {
        putf(o, "/G%d gs\n", a);
        d->alpha[a] = true;
        d->fa = d->sa = a;
    }
    float q[3][2];  // where the corners of the unit square go: left below, right below, left above
    for (int j = 0; j < 3; j++) {
        float s_ = j == 1, t = j != 2, u = s_, v = t;
        switch (d->pic[i].turn) {  // as EXIF counts them
        case 2: u = 1 - s_; break;
        case 3: u = 1 - s_, v = 1 - t; break;
        case 4: v = 1 - t; break;
        case 5: u = t, v = s_; break;
        case 6: u = 1 - t, v = s_; break;
        case 7: u = 1 - t, v = 1 - s_; break;
        case 8: u = t, v = 1 - s_; break;
        }
        for (int i = 0; i < 2; i++) q[j][i] = at[i] + u * (at[2 + i] - at[i]) + v * (at[4 + i] - at[i]);
    }
    put(o, "q ", 2);
    for (int j = 0; j < 4 && part; j++) num(o, part[j * 2]), num(o, part[j * 2 + 1]), put(o, j ? "l " : "m ", 2);
    if (part) put(o, "h W n ", -1);
    for (int j = 1; j < 3; j++) num(o, q[j][0] - q[0][0]), num(o, q[j][1] - q[0][1]);
    num(o, q[0][0]), num(o, q[0][1]);
    putf(o, "cm /I%d Do Q\n", i);
}

static void on_picture(struct sink *k, struct canvas *c, const struct image *m, struct rect r, float alpha_) {
    if (r.w > 0 && r.h > 0) on_placed(k, c, m, (float[]){ r.x, r.y, r.x + r.w, r.y, r.x, r.y + r.h }, NULL, alpha_);
}

struct pdf *pdf_new(const char *title) {
    struct pdf *d = calloc(1, sizeof(*d));
    d->sink = (struct sink){ on_path, on_stroke, on_glyph, on_picture, on_placed };
    snprintf(d->title, sizeof(d->title), "%s", title ? title : "");
    d->fd = -1;
    put(&d->out, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n", -1);
    return d;
}

void pdf_to(struct pdf *d, const char *path) {
    d->tmp = strdup(sfmt("%s.%d.part", path, getpid()));
    d->fd = open(d->tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (d->fd < 0) free(d->tmp), d->tmp = NULL;  // pdf_save() will say why
}

static void page_end(struct pdf *d) {
    if (!d->npg) return;
    end_text(d);
    if (d->clipped) put(&page(d)->s, "Q\n", 2);
    d->clipped = false;
    struct ppage *p = page(d);
    if (p->body) return;
    stream(d, p->body = obj(d), "", p->s.b, p->s.n, true);
    free(p->s.b), p->s = (struct str){ 0 };
}

struct canvas *pdf_page(struct pdf *d, float w, float h) {
    page_end(d);
    d->pg = realloc(d->pg, (d->npg + 1) * sizeof(*d->pg));
    struct ppage *p = &d->pg[d->npg++];
    memset(p, 0, sizeof(*p));
    p->w = w;
    p->h = h;
    state(d);
    num(&p->s, 1.0f / UNIT);
    put(&p->s, "0 0 ", 4);
    num(&p->s, -1.0f / UNIT);
    put(&p->s, "0 ", 2);
    num(&p->s, h);
    put(&p->s, "cm 1 J 1 j\n", -1);
    d->c = canvas_for(NULL, ceilf(w * UNIT), ceilf(h * UNIT), 0, UNIT);
    d->c.sink = &d->sink;
    return &d->c;
}

static struct pannot *annot(struct pdf *d, struct rect r) {
    d->an = realloc(d->an, (d->nan + 1) * sizeof(*d->an));
    struct pannot *a = &d->an[d->nan++];
    *a = (struct pannot){ .page = d->npg - 1, .r = r };
    return a;
}

void pdf_link(struct pdf *d, struct rect r, const char *url) {
    if (d->npg && *url) annot(d, r)->url = strdup(url);
}

void pdf_goto(struct pdf *d, struct rect r, int to, float y) {
    if (d->npg) {
        struct pannot *a = annot(d, r);
        a->to = to;
        a->y = y;
    }
}

void pdf_mark(struct pdf *d, int level, const char *title, float y) {
    if (!d->npg) return;
    d->mk = realloc(d->mk, (d->nmk + 1) * sizeof(*d->mk));
    d->mk[d->nmk++] = (struct pmark){ d->npg - 1, level, strdup(title), y };
}

// ---- the file -----------------------------------------------------------------------------------
static void ptext(struct str *o, const char *s) {  // a text string: UTF-16 with a mark
    put(o, "<FEFF", -1);
    while (*s) {
        u32 c;
        int n = utf8_get(s, &c);
        if (!n) break;
        s += n;
        if (c > 0xFFFF) {
            c -= 0x10000;
            putf(o, "%04X%04X", 0xD800 + (c >> 10), 0xDC00 + (c & 1023));
        } else putf(o, "%04X", c);
    }
    put(o, ">", 1);
}

static void w16(struct str *o, u32 v) {
    char b[2] = { v >> 8, v };
    put(o, b, 2);
}

static void w32(struct str *o, u32 v) {
    w16(o, v >> 16);
    w16(o, v & 0xFFFF);
}

// the parts of composite letters
static void need_glyph(u8 *on, int nglyph, const u8 *glyf, const u8 *loca, bool wide, int g, int depth) {
    if (g < 0 || g >= nglyph || depth > 6) return;
    on[g] |= 1;
    u32 a = wide ? be32(loca + g * 4) : be16(loca + g * 2) * 2u,
        b = wide ? be32(loca + g * 4 + 4) : be16(loca + g * 2 + 2) * 2u;
    if (b < a + 12 || (i16)be16(glyf + a) >= 0) return;
    for (const u8 *p = glyf + a + 10;;) {
        u16 fl = be16(p), k = be16(p + 2);
        need_glyph(on, nglyph, glyf, loca, wide, k, depth + 1);
        p += 4 + (fl & 1 ? 4 : 2) + (fl & 8 ? 2 : fl & 0x40 ? 4 : fl & 0x80 ? 8 : 0);
        if (!(fl & 0x20) || p + 4 > glyf + b) break;
    }
}

char *pdf_subset(const u8 *t, size_t n, u8 *on, int nglyph, const u8 *cmap, size_t ncmap, size_t *len) {
    struct str o = { 0 };
    size_t l, gl, ll;
    const u8 *head = table(t, n, "head", &l), *glyf = table(t, n, "glyf", &gl), *loca = table(t, n, "loca", &ll);
    bool wide = head && be16(head + 50);
    if (!head || !glyf || !loca || ll < (size_t)(nglyph + 1) * (wide ? 4 : 2)) {
        put(&o, (const char *)t, n);
        return *len = o.n, o.b;
    }
    on[0] = 1;
    for (int g = 0; g < nglyph; g++)
        if (on[g]) need_glyph(on, nglyph, glyf, loca, wide, g, 0);
    struct str ng = { 0 }, nl = { 0 };
    for (int g = 0; g < nglyph; g++) {
        w32(&nl, ng.n);
        if (!on[g]) continue;
        u32 a = wide ? be32(loca + g * 4) : be16(loca + g * 2) * 2u,
            b = wide ? be32(loca + g * 4 + 4) : be16(loca + g * 2 + 2) * 2u;
        if (b > a && b <= gl) put(&ng, (const char *)glyf + a, b - a);
        while (ng.n & 3) put(&ng, "", 1);
    }
    w32(&nl, ng.n);
    if (!ng.n) put(&ng, "\0\0\0", 4);
    static const char *const T_[] = { "cmap", "cvt ", "fpgm", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "prep" };
    int k = 0;
    for (int i = 0; i < LEN(T_); i++)
        if (i ? table(t, n, T_[i], &l) != NULL : ncmap > 0) k++;
    int sh = 0;
    while (2 << sh <= k) sh++;
    w32(&o, 0x00010000);
    w16(&o, k);
    w16(&o, 16 << sh);
    w16(&o, sh);
    w16(&o, k * 16 - (16 << sh));
    u32 at = 12 + k * 16;
    struct str body = { 0 };
    for (int i = 0; i < LEN(T_); i++) {
        const u8 *p = i ? table(t, n, T_[i], &l) : cmap;
        if (!i) l = ncmap;
        if (!p || !l) continue;
        if (!strcmp(T_[i], "glyf")) {
            p = (void *)ng.b;
            l = ng.n;
        }
        if (!strcmp(T_[i], "loca")) {
            p = (void *)nl.b;
            l = nl.n;
        }
        size_t from = body.n;
        put(&body, (const char *)p, l);
        if (!strcmp(T_[i], "head")) {
            body.b[from + 50] = 0;
            body.b[from + 51] = 1;
        }
        while (body.n & 3) put(&body, "", 1);
        u32 sum = 0;
        for (size_t q = from; q < body.n; q += 4) sum += be32((u8 *)body.b + q);
        put(&o, T_[i], 4);
        w32(&o, sum);
        w32(&o, at + from);
        w32(&o, l);
    }
    put(&o, body.b, body.n);
    free(body.b);
    free(ng.b);
    free(nl.b);
    return *len = o.n, o.b;
}

static struct str subset(struct pfont *f, int font) {  // the font file with the outlines of the letters in use only
    struct str o = { 0 };
    size_t n;
    const u8 *t = font_data(font, &n);
    o.b = pdf_subset(t, n, f->on, f->nglyph, NULL, 0, &o.n);
    return o;
}

static void font_out(struct pdf *d, int i) {
    static const char *const NAME[F_ARIAL] = { "Inter-Regular", "Inter-Medium", "Inter-SemiBold", "Inter-Italic",
        "Inter-BoldItalic", "JetBrainsMono-Regular", "JetBrainsMono-Bold", "LiberationSerif", "LiberationSerif-Bold",
        "LiberationSerif-Italic", "LiberationSerif-BoldItalic", "DejaVuSans" };
    static const char *const WIDE[] = { "LiberationSans", "LiberationSerif", "LiberationMono", "Carlito", "Caladea",
        "Gelasio", "ComicNeue", "DejaVuSans" },
                             *const STYLE[] = { "", "-Bold", "-Italic", "-BoldItalic" };
    struct pfont *f = &d->font[i];
    char name[64];
    int wide = i < F_ARIAL ? -1 : (i - F_ARIAL) / 4;
    snprintf(name, sizeof(name), "VX%c%cCD+%s%s", 'A' + i % 26, 'B' + i / 26, wide < 0 ? NAME[i] : WIDE[wide],
        wide < 0 ? "" : STYLE[(i - F_ARIAL) & 3]);
    int cid = obj(d), desc = obj(d), file = obj(d), uni = obj(d);
    struct str *o = &d->out;
    size_t n, l;
    const u8 *t = font_data(i, &n), *head = table(t, n, "head", &l), *hhea = table(t, n, "hhea", &l);
    float k = 1000.0f / be16(head + 18);
    struct str s = subset(f, i);
    char x[64];
    snprintf(x, sizeof(x), "/Length1 %zu", s.n);
    stream(d, file, x, s.b, s.n, true);
    free(s.b);
    begin(d, f->obj);
    putf(o,
        "<</Type/Font/Subtype/Type0/BaseFont/%s/Encoding/Identity-H/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>\nendobj\n",
        name, cid, uni);
    begin(d, cid);
    putf(o,
        "<</Type/Font/Subtype/CIDFontType2/BaseFont/%s/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/FontDescriptor %d 0 R/CIDToGIDMap/Identity/DW 500/W[",
        name, desc);
    for (int g = 0; g < f->nglyph; g++)
        if (f->on[g]) {
            putf(o, "%d[", g);
            for (; g < f->nglyph && f->on[g]; g++) { num(o, width_of(i, g)); }
            put(o, "]", 1);
        }
    put(o, "]>>\nendobj\n", -1);
    begin(d, desc);
    putf(o,
        "<</Type/FontDescriptor/FontName/%s/Flags %d/FontBBox[%.0f %.0f %.0f %.0f]/ItalicAngle %d/Ascent %.0f/Descent %.0f/CapHeight 700/StemV %d/FontFile2 %d 0 R>>\nendobj\n",
        name,
        4 | (i == F_MONO || i == F_MONOBOLD || wide == 2) |
            ((i >= F_SERIF && i < F_OTHER) || wide == 1 || wide == 4 || wide == 5 ? 2 : 0),
        (i16)be16(head + 36) * k, (i16)be16(head + 38) * k, (i16)be16(head + 40) * k, (i16)be16(head + 42) * k,
        strstr(name, "Italic") ? -12 : 0, (i16)be16(hhea + 4) * k, (i16)be16(hhea + 6) * k,
        strstr(name, "Bold") ? 140 : 80, file);
    struct str u = { 0 };
    put(&u,
        "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n/CIDSystemInfo<</Registry(Adobe)/Ordering(UCS)/Supplement 0>>def\n/CMapName/Adobe-Identity-UCS def /CMapType 2 def\n1 begincodespacerange <0000><FFFF> endcodespacerange\n",
        -1);
    int c = 0;
    for (int g = 0; g < f->nglyph; g++) c += f->cp[g] != 0;
    for (int g = 0, left = 0; g < f->nglyph; g++)
        if (f->cp[g]) {
            if (!left) {
                left = MIN(c, 100);
                putf(&u, "%d beginbfchar\n", left);
            }
            u32 v = f->cp[g];
            if (v > 0xFFFF) {
                v -= 0x10000;
                putf(&u, "<%04X><%04X%04X>\n", g, 0xD800 + (v >> 10), 0xDC00 + (v & 1023));
            } else putf(&u, "<%04X><%04X>\n", g, v);
            c--;
            if (!--left) put(&u, "endbfchar\n", -1);
        }
    put(&u, "endcmap CMapName currentdict /CMap defineresource pop end end\n", -1);
    stream(d, uni, "", u.b, u.n, true);
    free(u.b);
}

static void marks_out(struct pdf *d, int root) {  // the outline as a tree of objects
    int first = d->nobj + 1;
    for (int i = 0; i < d->nmk; i++) obj(d);
    struct str *o = &d->out;
    int top_first = 0, top_last = 0, tops = 0;
    for (int i = 0; i < d->nmk; i++) {
        struct pmark *m = &d->mk[i];
        int up = root, prev = 0, next = 0, kid = 0, last = 0, kids = 0;
        for (int k = i - 1; k >= 0; k--) {
            if (d->mk[k].level < m->level) {
                up = first + k;
                break;
            }
            if (d->mk[k].level == m->level && !prev) prev = first + k;
        }
        for (int k = i + 1; k < d->nmk && d->mk[k].level >= m->level; k++)
            if (d->mk[k].level == m->level) {
                next = first + k;
                break;
            }
        int lv = i + 1 < d->nmk && d->mk[i + 1].level > m->level ? d->mk[i + 1].level : 0;
        if (lv)
            for (int k = i + 1; k < d->nmk && d->mk[k].level > m->level; k++)
                if (d->mk[k].level == lv) {
                    if (!kid) kid = first + k;
                    last = first + k;
                    kids++;
                }
        if (up == root) {
            if (!top_first) top_first = first + i;
            top_last = first + i;
            tops++;
        }
        begin(d, first + i);
        put(o, "<</Title", -1);
        ptext(o, m->title);
        putf(o, "/Parent %d 0 R/Dest[%d 0 R/XYZ 0 %.1f null]", up, d->pg[m->page].obj, d->pg[m->page].h - m->y);
        if (prev) putf(o, "/Prev %d 0 R", prev);
        if (next) putf(o, "/Next %d 0 R", next);
        if (kid) putf(o, "/First %d 0 R/Last %d 0 R/Count %d", kid, last, kids);
        put(o, ">>\nendobj\n", -1);
    }
    begin(d, root);
    putf(o, "<</Type/Outlines/First %d 0 R/Last %d 0 R/Count %d>>\nendobj\n", top_first, top_last, tops);
}

int pdf_save(struct pdf *d, const char *path) {
    if (!d->npg) pdf_page(d, 595, 842);
    page_end(d);
    struct str *o = &d->out;
    int cat = obj(d), pages = obj(d), info = obj(d), res = obj(d), marks = 0;
    for (int i = 0; i < d->npg; i++) d->pg[i].obj = obj(d);
    for (int i = 0; i < NFONTS; i++)
        if (d->font[i].used) d->font[i].obj = obj(d);
    if (d->nmk) {
        int lo = d->mk[0].level;
        for (int i = 1; i < d->nmk; i++) lo = MIN(lo, d->mk[i].level);
        d->mk[0].level = lo;
        for (int i = 1; i < d->nmk; i++) d->mk[i].level = MIN(d->mk[i].level, d->mk[i - 1].level + 1);
        marks = obj(d);
        marks_out(d, marks);
    }
    for (int i = 0; i < d->npg; i++) {
        struct ppage *p = &d->pg[i];
        begin(d, p->obj);
        putf(o, "<</Type/Page/Parent %d 0 R/MediaBox[0 0 %.2f %.2f]/Resources %d 0 R/Contents %d 0 R", pages, p->w,
            p->h, res, p->body);
        bool any = false;
        for (int k = 0; k < d->nan; k++)
            if (d->an[k].page == i) {
                struct pannot *a = &d->an[k];
                if (!any) put(o, "/Annots[", -1);
                any = true;
                putf(o, "<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[%.1f %.1f %.1f %.1f]", a->r.x,
                    p->h - a->r.y - a->r.h, a->r.x + a->r.w, p->h - a->r.y);
                if (a->url) {
                    put(o, "/A<</S/URI/URI(", -1);
                    for (const char *s = a->url; *s; s++) {
                        if (strchr("()\\", *s)) put(o, "\\", 1);
                        if ((u8)*s < 32) continue;
                        if ((u8)*s > 126) putf(o, "%%%02X", (u8)*s);
                        else put(o, s, 1);
                    }
                    put(o, ")>>>>", -1);
                } else {
                    int to = CLAMP(a->to, 0, d->npg - 1);
                    putf(o, "/Dest[%d 0 R/XYZ 0 %.1f null]>>", d->pg[to].obj, d->pg[to].h - a->y);
                }
            }
        put(o, any ? "]>>\nendobj\n" : ">>\nendobj\n", -1);
    }
    for (int i = 0; i < NFONTS; i++)
        if (d->font[i].used) font_out(d, i);
    begin(d, res);
    put(o, "<</ProcSet[/PDF/Text/ImageC/ImageB]/Font<<", -1);
    for (int i = 0; i < NFONTS; i++)
        if (d->font[i].used) putf(o, "/F%d %d 0 R", i, d->font[i].obj);
    put(o, ">>/XObject<<", -1);
    for (int i = 0; i < d->npic; i++) putf(o, "/I%d %d 0 R", i, d->pic[i].obj);
    put(o, ">>/ExtGState<<", -1);
    for (int i = 0; i < 256; i++)
        if (d->alpha[i]) putf(o, "/G%d<</ca %.3f/CA %.3f>>", i, i / 255.0, i / 255.0);
    put(o, ">>/Shading<<", -1);
    for (int i = 0; i < d->nsh; i++) {
        struct pshade *s = &d->sh[i];
        putf(o, "/S%d<</ShadingType 2/ColorSpace/DeviceRGB/Extend[true true]/Coords[", i);
        nums(o, s->g, 4);
        put(o, "]/Function<</FunctionType 2/N 1/Domain[0 1]/C0[", -1);
        rgb(o, s->a, "]/C1[");
        rgb(o, s->b, "]>>>>");
    }
    put(o, ">>>>\nendobj\n", -1);
    begin(d, pages);
    putf(o, "<</Type/Pages/Count %d/Kids[", d->npg);
    for (int i = 0; i < d->npg; i++) putf(o, "%d 0 R ", d->pg[i].obj);
    put(o, "]>>\nendobj\n", -1);
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    begin(d, info);
    put(o, "<</Title", -1);
    ptext(o, d->title);
    putf(o, "/CreationDate(D:%04d%02d%02d%02d%02d%02dZ)>>\nendobj\n", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec);
    begin(d, cat);
    putf(o, "<</Type/Catalog/Pages %d 0 R/ViewerPreferences<</DisplayDocTitle true>>", pages);
    if (marks) putf(o, "/Outlines %d 0 R/PageMode/UseOutlines", marks);
    put(o, ">>\nendobj\n", -1);
    size_t xref = d->gone + o->n;
    putf(o, "xref\n0 %d\n0000000000 65535 f \n", d->nobj + 1);
    for (int i = 1; i <= d->nobj; i++) putf(o, "%010zu 00000 n \n", d->off[i]);
    putf(o, "trailer\n<</Size %d/Root %d 0 R/Info %d 0 R>>\nstartxref\n%zu\n%%%%EOF\n", d->nobj + 1, cat, info, xref);
    int r;
    if (d->fd >= 0) {
        flush(d, true);
        r = d->failed || fsync(d->fd) ? -1 : 0;
        int e = errno;
        if (close(d->fd) && !r) r = -1, e = errno;
        if (!r && rename(d->tmp, path)) r = -1, e = errno;
        if (r) unlink(d->tmp);
        errno = e;
    } else r = write_file(path, o->b, o->n);
    int e = errno;
    for (int i = 0; i < NFONTS; i++) {
        free(d->font[i].cp);
        free(d->font[i].on);
    }
    for (int i = 0; i < d->nan; i++) free(d->an[i].url);
    for (int i = 0; i < d->nmk; i++) free(d->mk[i].title);
    free(d->tmp);
    free(d->pg);
    free(d->pic);
    free(d->an);
    free(d->mk);
    free(d->sh);
    free(d->off);
    free(o->b);
    free(d);
    errno = e;
    return r;
}
