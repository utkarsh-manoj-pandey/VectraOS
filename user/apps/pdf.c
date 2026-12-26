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
    const struct image *m;
    u64 hash;
    int w, h, obj;
    struct str data, mask;
    bool jpeg;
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
    int obj;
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
    struct str out;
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

static void deflated(struct str *o, const void *p, size_t n) {
    size_t m = 0;
    void *z = tdefl_compress_mem_to_heap(p, n, &m, TDEFL_WRITE_ZLIB_HEADER | 256);
    if (z) put(o, z, m);
    mz_free(z);
}

static void on_picture(struct sink *k, struct canvas *c, const struct image *m, struct rect r, float alpha_) {
    struct pdf *d = (void *)k;
    if (!seen(c) || r.w <= 0 || r.h <= 0) return;
    u64 h = 14695981039346656037ull;
    size_t n = (size_t)m->w * m->h;
    for (size_t i = 0; i < n; i += 1 + n / 20000) h = (h ^ m->px[i]) * 1099511628211ull;
    int i = 0;
    while (i < d->npic && !(d->pic[i].hash == h && d->pic[i].w == m->w && d->pic[i].h == m->h)) i++;
    if (i == d->npic) {
        d->pic = realloc(d->pic, (d->npic + 1) * sizeof(*d->pic));
        struct ppic *p = &d->pic[d->npic++];
        memset(p, 0, sizeof(*p));
        p->hash = h;
        p->w = m->w;
        p->h = m->h;
        u8 *b = malloc(n * 3), *a = malloc(n);
        bool clear_ = false;
        for (size_t q = 0; q < n; q++) {
            u32 v = m->px[q], al = v >> 24;
            a[q] = al;
            if (al != 255) clear_ = true;
            for (int s = 0; s < 3; s++) {
                u32 x = v >> (16 - s * 8) & 255;
                b[q * 3 + s] = al ? MIN(255, x * 255 / al) : 255;
            }
        }
        deflated(&p->data, b, n * 3);
        if (clear_) deflated(&p->mask, a, n);
        if (p->data.n > n && !clear_) {
            struct str j = { 0 };
            j.b = image_jpeg(m, 88, &j.n);
            if (j.n && j.n < p->data.n) {
                free(p->data.b);
                p->data = j;
                p->jpeg = true;
            } else free(j.b);
        }
        free(a);
        free(b);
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
    put(o, "q ", 2);
    num(o, r.w);
    put(o, "0 0 ", 4);
    num(o, -r.h);
    num(o, r.x);
    num(o, r.y + r.h);
    putf(o, "cm /I%d Do Q\n", i);
}

struct pdf *pdf_new(const char *title) {
    struct pdf *d = calloc(1, sizeof(*d));
    d->sink = (struct sink){ on_path, on_stroke, on_glyph, on_picture };
    snprintf(d->title, sizeof(d->title), "%s", title ? title : "");
    return d;
}

static void page_end(struct pdf *d) {
    if (!d->npg) return;
    end_text(d);
    if (d->clipped) put(&page(d)->s, "Q\n", 2);
    d->clipped = false;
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
// a number for an object that comes later
static int obj(struct pdf *d) {
    d->off = realloc(d->off, (d->nobj + 2) * sizeof(*d->off));
    d->off[++d->nobj] = 0;
    return d->nobj;
}

static void begin(struct pdf *d, int n) {
    d->off[n] = d->out.n;
    putf(&d->out, "%d 0 obj\n", n);
}

static void stream(struct pdf *d, int n, const char *dict, const struct str *s, bool pack) {
    struct str z = { 0 };
    if (pack) deflated(&z, s->n ? s->b : "", s->n);
    const struct str *w = pack ? &z : s;
    begin(d, n);
    putf(&d->out, "<<%s%s/Length %zu>>stream\n", dict, pack ? "/Filter/FlateDecode" : "", w->n);
    if (w->n) put(&d->out, w->b, w->n);
    put(&d->out, "\nendstream\nendobj\n", -1);
    free(z.b);
}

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
static void need_glyph(struct pfont *f, const u8 *glyf, const u8 *loca, bool wide, int g, int depth) {
    if (g < 0 || g >= f->nglyph || depth > 6) return;
    f->on[g] |= 1;
    u32 a = wide ? be32(loca + g * 4) : be16(loca + g * 2) * 2u,
        b = wide ? be32(loca + g * 4 + 4) : be16(loca + g * 2 + 2) * 2u;
    if (b < a + 12 || (i16)be16(glyf + a) >= 0) return;
    for (const u8 *p = glyf + a + 10;;) {
        u16 fl = be16(p), k = be16(p + 2);
        need_glyph(f, glyf, loca, wide, k, depth + 1);
        p += 4 + (fl & 1 ? 4 : 2) + (fl & 8 ? 2 : fl & 0x40 ? 4 : fl & 0x80 ? 8 : 0);
        if (!(fl & 0x20) || p + 4 > glyf + b) break;
    }
}

static struct str subset(struct pfont *f, int font) {  // the font file with the outlines of the letters in use only
    struct str o = { 0 };
    size_t n, l, gl, ll;
    const u8 *t = font_data(font, &n), *head = table(t, n, "head", &l), *glyf = table(t, n, "glyf", &gl),
             *loca = table(t, n, "loca", &ll);
    if (!head || !glyf || !loca) {
        put(&o, (const char *)t, n);
        return o;
    }
    bool wide = be16(head + 50);
    if (ll < (size_t)(f->nglyph + 1) * (wide ? 4 : 2)) {
        put(&o, (const char *)t, n);
        return o;
    }
    f->on[0] = 1;
    for (int g = 0; g < f->nglyph; g++)
        if (f->on[g]) need_glyph(f, glyf, loca, wide, g, 0);
    struct str ng = { 0 }, nl = { 0 };
    for (int g = 0; g < f->nglyph; g++) {
        w32(&nl, ng.n);
        if (!f->on[g]) continue;
        u32 a = wide ? be32(loca + g * 4) : be16(loca + g * 2) * 2u,
            b = wide ? be32(loca + g * 4 + 4) : be16(loca + g * 2 + 2) * 2u;
        if (b > a && b <= gl) put(&ng, (const char *)glyf + a, b - a);
        while (ng.n & 3) put(&ng, "", 1);
    }
    w32(&nl, ng.n);
    if (!ng.n) put(&ng, "\0\0\0", 4);
    static const char *const T_[] = { "cvt ", "fpgm", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "prep" };
    int k = 0;
    for (int i = 0; i < LEN(T_); i++)
        if (table(t, n, T_[i], &l)) k++;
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
        const u8 *p = table(t, n, T_[i], &l);
        if (!p) continue;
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
    return o;
}

static void font_out(struct pdf *d, int i) {
    static const char *const NAME[NFONTS] = { "Inter-Regular", "Inter-Medium", "Inter-SemiBold", "Inter-Italic",
        "Inter-BoldItalic", "JetBrainsMono-Regular", "JetBrainsMono-Bold", "LiberationSerif", "LiberationSerif-Bold",
        "LiberationSerif-Italic", "LiberationSerif-BoldItalic" };
    struct pfont *f = &d->font[i];
    char name[64];
    snprintf(name, sizeof(name), "VX%c%c%c%c+%s", 'A' + i, 'B', 'C', 'D', NAME[i]);
    int cid = obj(d), desc = obj(d), file = obj(d), uni = obj(d);
    struct str *o = &d->out;
    size_t n, l;
    const u8 *t = font_data(i, &n), *head = table(t, n, "head", &l), *hhea = table(t, n, "hhea", &l);
    float k = 1000.0f / be16(head + 18);
    struct str s = subset(f, i);
    char x[64];
    snprintf(x, sizeof(x), "/Length1 %zu", s.n);
    stream(d, file, x, &s, true);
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
        name, 4 | (i == F_MONO || i == F_MONOBOLD) | (i >= F_SERIF ? 2 : 0), (i16)be16(head + 36) * k,
        (i16)be16(head + 38) * k, (i16)be16(head + 40) * k, (i16)be16(head + 42) * k, strstr(name, "Italic") ? -12 : 0,
        (i16)be16(hhea + 4) * k, (i16)be16(hhea + 6) * k, strstr(name, "Bold") ? 140 : 80, file);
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
    stream(d, uni, "", &u, true);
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
    put(o, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n", -1);
    int cat = obj(d), pages = obj(d), info = obj(d), res = obj(d), marks = 0;
    for (int i = 0; i < d->npg; i++) d->pg[i].obj = obj(d);
    for (int i = 0; i < NFONTS; i++)
        if (d->font[i].used) d->font[i].obj = obj(d);
    for (int i = 0; i < d->npic; i++) d->pic[i].obj = obj(d);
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
        int body = obj(d);
        stream(d, body, "", &p->s, true);
        begin(d, p->obj);
        putf(o, "<</Type/Page/Parent %d 0 R/MediaBox[0 0 %.2f %.2f]/Resources %d 0 R/Contents %d 0 R", pages, p->w,
            p->h, res, body);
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
    for (int i = 0; i < d->npic; i++) {
        struct ppic *p = &d->pic[i];
        char x[300];
        int m = 0;
        if (p->mask.n) {
            m = obj(d);
            snprintf(x, sizeof(x),
                "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceGray/BitsPerComponent 8/Filter/FlateDecode",
                p->w, p->h);
            stream(d, m, x, &p->mask, false);
        }
        char y[32] = "";
        if (m) snprintf(y, sizeof(y), "/SMask %d 0 R", m);
        snprintf(x, sizeof(x),
            "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8/Interpolate true/Filter/%s%s",
            p->w, p->h, p->jpeg ? "DCTDecode" : "FlateDecode", y);
        stream(d, p->obj, x, &p->data, false);
    }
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
    size_t xref = o->n;
    putf(o, "xref\n0 %d\n0000000000 65535 f \n", d->nobj + 1);
    for (int i = 1; i <= d->nobj; i++) putf(o, "%010zu 00000 n \n", d->off[i]);
    putf(o, "trailer\n<</Size %d/Root %d 0 R/Info %d 0 R>>\nstartxref\n%zu\n%%%%EOF\n", d->nobj + 1, cat, info, xref);
    int r = write_file(path, o->b, o->n), e = errno;
    for (int i = 0; i < d->npg; i++) free(d->pg[i].s.b);
    for (int i = 0; i < NFONTS; i++) {
        free(d->font[i].cp);
        free(d->font[i].on);
    }
    for (int i = 0; i < d->npic; i++) {
        free(d->pic[i].data.b);
        free(d->pic[i].mask.b);
    }
    for (int i = 0; i < d->nan; i++) free(d->an[i].url);
    for (int i = 0; i < d->nmk; i++) free(d->mk[i].title);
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
