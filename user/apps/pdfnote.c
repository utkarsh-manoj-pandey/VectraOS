// SPDX-License-Identifier: GPL-3.0-or-later
// What notes look like when the file has no picture of them, and the pictures of notes that are written here.
#include "pdfnote.h"
#include "pdffont.h"

// ---- text in a standard font ----------------------------------------------------------------------------------------
void nt_begin(struct ntext *t, struct pdfin *d, const char *font, bool bold, bool italic) {
    static const char *const FACE[3][4] = { { "Helvetica", "Helvetica-Bold", "Helvetica-Oblique",
                                                "Helvetica-BoldOblique" },
        { "Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic" },
        { "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique" } };
    memset(t, 0, sizeof(*t));
    t->d = d;
    if (strlen(font) == 4 &&
        strstr("Helv HeBo HeOb HeBO TiRo TiBo TiIt TiBI Cour CoBo CoOb CoBO", font)) {  // names that forms use
        bold |= font[2] == 'B',
            italic |=
            !strcmp(font + 2, "Ob") || !strcmp(font + 2, "It") || !strcmp(font + 2, "BO") || !strcmp(font + 2, "BI");
        font = *font == 'T' ? "Times-Roman" : *font == 'C' ? "Courier" : "Helvetica";
    }
    const struct pfont *f = pf_plain(d, *font ? font : "Helvetica");
    bold |= f->bold, italic |= f->italic;
    snprintf(t->face, sizeof(t->face), "%s", FACE[f->mono ? 2 : f->serif ? 1 : 0][bold + 2 * italic]);
    memcpy(t->uni, pf_plain(d, "Helvetica")->uni, sizeof(t->uni));
    t->uni[' '] = ' ', t->uni[160] = 160, t->uni[173] = 0xAD;
}

static int nt_find(const struct ntext *t, u32 c) {
    if (c == '\n') return '\n';
    if (c == '\t') return ' ';
    if (c >= 32 && c < 127) return c;
    for (int i = 1; c > 126 && i < 256; i++)
        if (t->uni[i] == c && i != '\n' && i != '\r') return i;
    return 0;
}

void nt_scan(struct ntext *t, const char *s) {
    for (u32 c; *s;) {
        s += utf8_get(s, &c);
        if (c < 32 && c != '\n' && c != '\t') continue;
        int k = nt_find(t, c), i = 0;
        if (k) t->used[k] = true;
        else {
            while (i < t->nmiss && t->miss[i] != c) i++;
            if (i == t->nmiss && i < (int)LEN(t->miss)) t->miss[t->nmiss++] = c;
        }
    }
}

void nt_ready(struct ntext *t) {
    struct text o = { 0 };
    tx_f(&o, "<</Type/Font/Subtype/Type1/BaseFont/%s/Encoding", t->face);
    if (!t->nmiss) tx_f(&o, "/WinAnsiEncoding>>");
    else {
        tx_f(&o, "<</Type/Encoding/BaseEncoding/WinAnsiEncoding/Differences[");
        static const u8 FREE[] = { 129, 141, 143, 144, 157, 1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 14, 15, 16, 17, 18, 19, 20,
            21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 127 };
        for (int i = 0, k = 0; i < t->nmiss; i++) {
            int at;
            do at = k < (int)sizeof(FREE) ? FREE[k] : 255 - (k - (int)sizeof(FREE)), k++;
            while (at > 32 && t->used[at]);
            if (at == 32) break;
            char b[40];
            t->uni[at] = t->miss[i], t->used[at] = true;
            tx_f(&o, "%d/%s ", at, pf_name_for(t->miss[i], b, sizeof(b)));
        }
        tx_f(&o, "]>>>>");
    }
    t->obj = pd_make(t->d, 0, o.s, o.n, NULL, 0);
    struct pfont *f = pf_get(t->d, &t->obj->o);
    for (int i = 0; i < 256; i++) t->w[i] = pf_width(f, i, i);
    free(o.s);
}

int nt_code(const struct ntext *t, const char *s, u8 *b, int n) {
    int k = 0;
    for (u32 c; *s && k < n;) {
        s += utf8_get(s, &c);
        if (c == '\r') continue;
        int at = nt_find(t, c);
        if (at) b[k++] = at;
        else if (c >= 32) b[k++] = '?';
    }
    return k;
}

float nt_width(const struct ntext *t, const u8 *s, int n, float size) {
    float w = 0;
    for (int i = 0; i < n; i++)
        if (s[i] != '\n') w += t->w[s[i]];
    return w * size;
}

int nt_wrap(const struct ntext *t, const u8 *s, int n, float size, float width, struct nline *l, int most) {
    int k = 0, a = 0;
    while (k < most) {
        int i = a, stop = -1;  // stop: behind the last place where the line may end
        float w = 0, ws = 0;
        while (i < n && s[i] != '\n') {
            float c = t->w[s[i]] * size;
            if (w + c > width && s[i] != ' ' && i > a) break;
            w += c;
            if (s[i] == ' ' || (s[i] == '-' && i > a)) stop = i + 1, ws = s[i] == ' ' ? w - c : w;
            i++;
        }
        if (i >= n || s[i] == '\n') {
            l[k++] = (struct nline){ a, i, w };
            if (i >= n) break;
            a = i + 1;
        } else if (stop > a) l[k++] = (struct nline){ a, stop, ws }, a = stop;
        else l[k++] = (struct nline){ a, i, w }, a = i;
    }
    return k;
}

void nt_end(struct ntext *t) { change_free(t->obj), t->obj = NULL; }

// ---- helpers --------------------------------------------------------------------------------------------------------
struct look {
    struct pdfin *d;
    const struct obj *a;
    struct text s;     // the commands
    struct text font;  // for the resources
    float r[4];        // Rect
    float b[4];        // BBox
    float alpha;
    bool multiply;
};

static void nums(struct text *s, int n, const float *v) {
    for (int i = 0; i < n; i++) tx_num(s, roundf(v[i] * 1000) / 1000), tx_add(s, " ", 1);
}
#define OP(s, op, ...) \
    (nums(s, sizeof((float[]){ __VA_ARGS__ }) / 4, (float[]){ __VA_ARGS__ }), tx_add(s, op "\n", sizeof(op)))
#define DO(s, op) tx_add(s, op "\n", sizeof(op))

static bool hue(struct look *l, const struct obj *c, bool stroke) {  // false: no colour
    float v[4];
    int n = pd_floats(l->d, c, v, 4);
    if (n != 1 && n != 3 && n != 4) return false;
    nums(&l->s, n, v);
    tx_f(&l->s, "%s\n", n == 1 ? (stroke ? "G" : "g") : n == 3 ? (stroke ? "RG" : "rg") : stroke ? "K" : "k");
    return true;
}

static float border(struct look *l, float other) {  // sets the pen, returns its width
    struct pdfin *d = l->d;
    const struct obj *bs = pd_get(d, l->a, "BS"), *b = pd_get(d, l->a, "Border"), *dash = &pd_nil;
    float w = other, v[8];
    if (bs->t == O_DICT) {
        w = pd_num(pd_get(d, bs, "W"), 1);
        if (pd_is(pd_get(d, bs, "S"), "D")) dash = pd_get(d, bs, "D");
        if (pd_is(pd_get(d, bs, "S"), "D") && dash->t != O_ARR) DO(&l->s, "[3] 0 d");
    } else if (b->t == O_ARR && b->n >= 3) w = pd_num(pd_at(d, b, 2), 1), dash = pd_at(d, b, 3);
    w = clampf(w, 0, 1000);
    int n = pd_floats(d, dash, v, 8);
    float sum = 0;
    for (int i = 0; i < n; i++) sum += v[i];
    if (n && sum > 0) tx_f(&l->s, "["), nums(&l->s, n, v), tx_f(&l->s, "] 0 d\n");
    OP(&l->s, "w", w);
    return w;
}

static void wider(struct look *l, float x, float y, float by) {
    l->b[0] = MIN(l->b[0], x - by), l->b[1] = MIN(l->b[1], y - by), l->b[2] = MAX(l->b[2], x + by),
    l->b[3] = MAX(l->b[3], y + by);
}

static void round_box(struct text *s, float x0, float y0, float x1, float y1, float r) {
    float k = r * .4477f;
    OP(s, "m", x0 + r, y0), OP(s, "l", x1 - r, y0), OP(s, "c", x1 - k, y0, x1, y0 + k, x1, y0 + r);
    OP(s, "l", x1, y1 - r), OP(s, "c", x1, y1 - k, x1 - k, y1, x1 - r, y1), OP(s, "l", x0 + r, y1);
    OP(s, "c", x0 + k, y1, x0, y1 - k, x0, y1 - r), OP(s, "l", x0, y0 + r),
        OP(s, "c", x0, y0 + k, x0 + k, y0, x0 + r, y0);
    DO(s, "h");
}

static void ellipse(struct text *s, float x0, float y0, float x1, float y1) {
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, a = (x1 - x0) / 2, b = (y1 - y0) / 2, k = .5522848f;
    OP(s, "m", cx + a, cy), OP(s, "c", cx + a, cy + b * k, cx + a * k, cy + b, cx, cy + b),
        OP(s, "c", cx - a * k, cy + b, cx - a, cy + b * k, cx - a, cy);
    OP(s, "c", cx - a, cy - b * k, cx - a * k, cy - b, cx, cy - b),
        OP(s, "c", cx + a * k, cy - b, cx + a, cy - b * k, cx + a, cy);
    DO(s, "h");
}

// the end of a line at x y that comes from the direction dx dy; returns how much shorter the line has to be
static float ending(struct look *l, const char *kind, float x, float y, float dx, float dy, float w, bool filled) {
    struct text *s = &l->s;
    float n = hypotf(dx, dy), z = 3 + 3 * w;
    if (n < .001f || !*kind || !strcmp(kind, "None")) return 0;
    dx /= n, dy /= n;
    float px = -dy, py = dx, cut = 0;
    wider(l, x, y, z * 1.5f + w);
    if (!strcmp(kind, "Butt")) OP(s, "m", x + px * z, y + py * z), OP(s, "l", x - px * z, y - py * z), DO(s, "S");
    else if (!strcmp(kind, "Slash")) {
        float ax = px * .866f + dx * .5f, ay = py * .866f + dy * .5f;
        OP(s, "m", x + ax * z, y + ay * z), OP(s, "l", x - ax * z, y - ay * z), DO(s, "S");
    } else if (strstr(kind, "Arrow")) {
        float back = *kind == 'R' ? -1 : 1, len = z * 1.4f * back, half = z * .75f;
        OP(s, "m", x - dx * len + px * half, y - dy * len + py * half), OP(s, "l", x, y),
            OP(s, "l", x - dx * len - px * half, y - dy * len - py * half);
        if (strstr(kind, "Closed")) DO(s, "h"), cut = back > 0 ? z * .9f : 0;
        tx_f(s, strstr(kind, "Closed") ? filled ? "B\n" : "S\n" : "S\n");
    } else if (!strcmp(kind, "Circle"))
        ellipse(s, x - z / 2, y - z / 2, x + z / 2, y + z / 2), tx_f(s, filled ? "B\n" : "S\n"), cut = z / 2;
    else if (!strcmp(kind, "Square"))
        OP(s, "re", x - z / 2, y - z / 2, z, z), tx_f(s, filled ? "B\n" : "S\n"), cut = z / 2;
    else if (!strcmp(kind, "Diamond")) {
        OP(s, "m", x + z / 1.5f, y), OP(s, "l", x, y + z / 1.5f), OP(s, "l", x - z / 1.5f, y),
            OP(s, "l", x, y - z / 1.5f), DO(s, "h");
        tx_f(s, filled ? "B\n" : "S\n"), cut = z / 1.5f;
    }
    return cut;
}

static float *points_of(struct pdfin *d, const struct obj *o, int *n) {  // pairs of numbers, malloc'ed
    int k = o->t == O_ARR ? MIN(o->n, 200000) / 2 : 0;
    float *v = malloc(MAX(k, 1) * 8);
    if (!v) abort();
    for (int i = 0; i < 2 * k; i++) v[i] = clampf(pd_num(pd_at(d, o, i), 0), -1e7f, 1e7f);
    *n = k;
    return v;
}

// ---- the kinds ------------------------------------------------------------------------------------------------------
static void marks(struct look *l, char kind) {  // h highlight, u underline, s strike out, z zigzag
    int n;
    float *v = points_of(l->d, pd_get(l->d, l->a, "QuadPoints"), &n);
    struct text *s = &l->s;
    if (n < 4) {
        float q[8] = { l->r[0], l->r[3], l->r[2], l->r[3], l->r[0], l->r[1], l->r[2], l->r[1] };
        v = realloc(v, sizeof(q));
        if (!v) abort();
        memcpy(v, q, sizeof(q)), n = 4;
    }
    if (!hue(l, pd_get(l->d, l->a, "C"), kind != 'h')) tx_f(s, kind == 'h' ? "1 .9 .2 rg\n" : "0 G\n");
    for (int i = 0; i + 4 <= n; i += 4) {
        float *p = v + 2 * i, q[8];
        // most programs write the upper two points first, the standard says something else
        bool level = (fabsf(p[1] - p[3]) < .01f && fabsf(p[5] - p[7]) < .01f) ||
            (fabsf(p[0] - p[2]) < .01f && fabsf(p[4] - p[6]) < .01f);
        if (level && fabsf(p[1] - p[3]) < .01f) {
            float x0 = MIN(MIN(p[0], p[2]), MIN(p[4], p[6])), x1 = MAX(MAX(p[0], p[2]), MAX(p[4], p[6])),
                  y0 = MIN(p[1], p[5]), y1 = MAX(p[1], p[5]);
            memcpy(q, (float[]){ x0, y1, x1, y1, x0, y0, x1, y0 }, sizeof(q)), p = q;
        }
        float h = hypotf(p[0] - p[4], p[1] - p[5]), w = hypotf(p[6] - p[4], p[7] - p[5]);
        for (int k = 0; k < 4; k++) wider(l, p[2 * k], p[2 * k + 1], kind == 'h' ? h * .2f : h * .1f);
        if (h < .01f || w < .01f) continue;
        float ux = (p[0] - p[4]) / h, uy = (p[1] - p[5]) / h, dx = (p[6] - p[4]) / w, dy = (p[7] - p[5]) / w,
              pen = MAX(.4f, h / 16);
        if (kind == 'h') {
            float o = h * .15f;  // round at the ends
            OP(s, "m", p[0], p[1]), OP(s, "l", p[2], p[3]);
            OP(s, "c", p[2] + (dx - ux) * o, p[3] + (dy - uy) * o, p[6] + (dx + ux) * o, p[7] + (dy + uy) * o, p[6],
                p[7]);
            OP(s, "l", p[4], p[5]),
                OP(s, "c", p[4] - (dx - ux) * o, p[5] - (dy - uy) * o, p[0] - (dx + ux) * o, p[1] - (dy + uy) * o, p[0],
                    p[1]);
            DO(s, "f");
            continue;
        }
        OP(s, "w", pen);
        float up = kind == 's' ? h * .4f : h * .08f;
        float x = p[4] + ux * up, y = p[5] + uy * up;
        OP(s, "m", x, y);
        if (kind == 'z') {
            float step = MAX(1, h / 8);
            for (int k = 1; k * step < w && k < 5000; k++)
                OP(s, "l", x + dx * k * step + ux * (k & 1 ? step : 0), y + dy * k * step + uy * (k & 1 ? step : 0));
        } else OP(s, "l", x + dx * w, y + dy * w);
        DO(s, "S");
    }
    free(v);
}

static void lines(struct look *l, bool closed, bool one) {  // Line, PolyLine, Polygon
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    int n;
    float *v = points_of(d, pd_get(d, l->a, one ? "L" : "Vertices"), &n);
    if (n >= 2) {
        if (!hue(l, pd_get(d, l->a, "C"), true)) DO(s, "0 G");
        bool in = hue(l, pd_get(d, l->a, "IC"), false);
        float w = border(l, 1);
        DO(s, "1 J 1 j");
        for (int i = 0; i < n; i++) wider(l, v[2 * i], v[2 * i + 1], w * 2 + 1);
        const struct obj *le = pd_get(d, l->a, "LE");
        float *a = v, *b = v + 2 * (n - 1), ca = 0, cb = 0;
        if (!closed && le->t == O_ARR) {
            ca = ending(l, pd_name(pd_at(d, le, 0)), a[0], a[1], a[0] - a[2], a[1] - a[3], w, in);
            cb = ending(l, pd_name(pd_at(d, le, 1)), b[0], b[1], b[0] - b[-2], b[1] - b[-1], w, in);
        }
        float la = hypotf(a[2] - a[0], a[3] - a[1]), lb = hypotf(b[0] - b[-2], b[1] - b[-1]);
        if (ca && la > ca + cb) a[0] += (a[2] - a[0]) * ca / la, a[1] += (a[3] - a[1]) * ca / la;
        if (cb && lb > ca + cb) b[0] -= (b[0] - b[-2]) * cb / lb, b[1] -= (b[1] - b[-1]) * cb / lb;
        for (int i = 0; i < n; i++)
            if (i) OP(s, "l", v[2 * i], v[2 * i + 1]);
            else OP(s, "m", v[0], v[1]);
        tx_f(s, closed ? in ? w > 0 ? "h B\n" : "h f\n" : "h S\n" : "S\n");
    }
    free(v);
}

static void ink(struct look *l) {
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    const struct obj *list = pd_get(d, l->a, "InkList");
    if (!hue(l, pd_get(d, l->a, "C"), true)) DO(s, "0 G");
    float w = border(l, 1);
    DO(s, "1 J 1 j");
    for (int i = 0; list->t == O_ARR && i < list->n && i < 20000; i++) {
        int n;
        float *v = points_of(d, pd_at(d, list, i), &n);
        if (n) OP(s, "m", v[0], v[1]), wider(l, v[0], v[1], w);
        if (n == 1) OP(s, "l", v[0] + .01f, v[1]);
        if (n == 2) OP(s, "l", v[2], v[3]), wider(l, v[2], v[3], w);
        for (int k = 1; k + 1 < n; k++) {  // round corners: through the middle of each part
            float *p = v + 2 * k, ex = k + 2 == n ? p[2] : (p[0] + p[2]) / 2,
                  ey = k + 2 == n ? p[3] : (p[1] + p[3]) / 2;
            float *o = p - 2, sx = k == 1 ? o[0] : (o[0] + p[0]) / 2, sy = k == 1 ? o[1] : (o[1] + p[1]) / 2;
            OP(s, "c", sx + (p[0] - sx) * 2 / 3, sy + (p[1] - sy) * 2 / 3, ex + (p[0] - ex) * 2 / 3,
                ey + (p[1] - ey) * 2 / 3, ex, ey);
            wider(l, p[0], p[1], w), wider(l, p[2], p[3], w);
        }
        if (n) DO(s, "S");
        free(v);
    }
}

static void round_or_square(struct look *l, bool round) {
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    float rd[4] = { 0 }, x0 = l->r[0], y0 = l->r[1], x1 = l->r[2], y1 = l->r[3];
    if (pd_floats(d, pd_get(d, l->a, "RD"), rd, 4) == 4) x0 += rd[0], y0 += rd[1], x1 -= rd[2], y1 -= rd[3];
    bool in = hue(l, pd_get(d, l->a, "IC"), false), pen = hue(l, pd_get(d, l->a, "C"), true);
    if (!pen && !in) DO(s, "0 G"), pen = true;
    float w = border(l, 1);
    x0 += w / 2, y0 += w / 2, x1 -= w / 2, y1 -= w / 2;
    if (x1 <= x0 || y1 <= y0) return;
    if (round) ellipse(s, x0, y0, x1, y1);
    else OP(s, "re", x0, y0, x1 - x0, y1 - y0);
    tx_f(s, in && pen && w > 0 ? "B\n" : in ? "f\n" : w > 0 ? "S\n" : "n\n");
}

// "0 0 1 rg /Helv 12 Tf": colour (as commands), font, size
static void style_of(struct pdfin *d, const struct obj *da, char *col, int ncol, char *font, int nfont, float *size) {
    struct mem m = { 0 };
    struct lex x;
    struct obj v[8];
    int n = 0;
    snprintf(col, ncol, "0 g\n"), snprintf(font, nfont, "Helvetica"), *size = 0;
    if (da->t != O_STR) return;
    lex_mem(&x, d, &m, da->s, da->n);
    for (int i = 0; i < 100; i++) {
        struct obj o = lex_next(&x);
        if (o.t != O_KEY) {
            if (n < 8) v[n++] = o;
            continue;
        }
        if (o.n < 0) break;
        if (!strcmp(x.key, "Tf") && n >= 2 && v[n - 2].t == O_NAME)
            snprintf(font, nfont, "%s", v[n - 2].s), *size = fabs(pd_num(&v[n - 1], 0));
        int want = !strcmp(x.key, "g") ? 1 : !strcmp(x.key, "rg") ? 3 : !strcmp(x.key, "k") ? 4 : 0;
        if (want && n >= want) {
            struct text t = { 0 };
            for (int k = n - want; k < n; k++) tx_num(&t, pd_num(&v[k], 0)), tx_add(&t, " ", 1);
            snprintf(col, ncol, "%s%s\n", t.s, x.key);
            free(t.s);
        }
        n = 0;
    }
    lex_done(&x), mem_free(&m);
    if (*size > 1000) *size = 1000;
}

static void font_real(struct pdfin *d, char *font, int n) {  // forms have short names for their fonts
    const struct obj *f =
        pd_get(d, pd_get(d, pd_get(d, pd_get(d, pd_get(d, &d->trailer, "Root"), "AcroForm"), "DR"), "Font"), font);
    const char *b = pd_name(pd_get(d, f, "BaseFont"));
    if (*b) snprintf(font, n, "%s", b);
}

static void use_font(struct look *l, const struct ntext *t) {
    if (l->font.n) return;
    pd_spell(&l->font, &t->obj->o, NULL);
}

static void show(struct look *l, const u8 *s, int n) { tx_str(&l->s, s, n), tx_f(&l->s, " Tj\n"); }

static char *words_of(struct pdfin *d, const struct obj *o) {  // malloc'ed; lines end with \n
    struct obj whole = pd_nil;
    size_t n = 0;
    char *b = NULL;
    if (o->t == O_STREAM) {
        b = (char *)pd_bytes(d, o, &n, 1 << 20);
        whole = (struct obj){ O_STR, (int)n, { .s = b ? b : "" } }, o = &whole;
    }
    int cap = o->t == O_STR ? o->n * 3 + 4 : o->t == O_NAME ? (int)strlen(o->s) + 4 : 40;
    char *s = calloc(1, cap), *w = s;
    if (!s) abort();
    if (o->t == O_NUM) snprintf(s, cap, "%g", o->v);
    else if (o->t == O_NAME) snprintf(s, cap, "%s", o->s);
    else pd_str(o, s, cap);
    for (char *p = s; *p; p++)
        if (*p == '\r') {
            *w++ = '\n';
            if (p[1] == '\n') p++;
        } else *w++ = *p;
    *w = 0;
    free(b);
    return s;
}

static void free_text(struct look *l) {
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    char col[80], font[64];
    float size, rd[4] = { 0 }, x0 = l->r[0], y0 = l->r[1], x1 = l->r[2], y1 = l->r[3];
    const struct obj *da = pd_get(d, l->a, "DA");
    style_of(d, da, col, sizeof(col), font, sizeof(font), &size);
    font_real(d, font, sizeof(font));
    if (pd_floats(d, pd_get(d, l->a, "RD"), rd, 4) == 4) x0 += rd[0], y0 += rd[1], x1 -= rd[2], y1 -= rd[3];
    bool back = hue(l, pd_get(d, l->a, "C"), false);
    tx_add(s, col, strlen(col));  // the frame has the colour of the text
    char *e = strrchr(col, ' ');
    if (e) {
        s->n -= strlen(e);  // rg -> RG
        for (char *p = e + 1; *p && *p != '\n'; p++) tx_f(s, "%s%c", p == e + 1 ? " " : "", toupper((u8)*p));
        tx_add(s, "\n", 1);
    }
    float w = border(l, back ? 0 : 1);
    int nc;
    float *cl = points_of(d, pd_get(d, l->a, "CL"), &nc);
    if (nc >= 2 && w > 0) {
        for (int i = 0; i < nc; i++) wider(l, cl[2 * i], cl[2 * i + 1], w * 2);
        ending(l, pd_name(pd_get(d, l->a, "LE")), cl[0], cl[1], cl[0] - cl[2], cl[1] - cl[3], w, back);
        for (int i = 0; i < nc; i++)
            if (i) OP(s, "l", cl[2 * i], cl[2 * i + 1]);
            else OP(s, "m", cl[0], cl[1]);
        DO(s, "S");
    }
    free(cl);
    if (back) {
        s->n = s->n;
        tx_f(s, "q\n"), hue(l, pd_get(d, l->a, "C"), false);
        OP(s, "re", x0 + w / 2, y0 + w / 2, x1 - x0 - w, y1 - y0 - w);
        tx_f(s, w > 0 ? "B\nQ\n" : "f\nQ\n");
    } else if (w > 0) OP(s, "re", x0 + w / 2, y0 + w / 2, x1 - x0 - w, y1 - y0 - w), DO(s, "S");
    char *text = words_of(d, pd_get(d, l->a, "Contents"));
    if (*text) {
        struct ntext t;
        if (size < 1) size = 12;
        nt_begin(&t, d, font, false, false), nt_scan(&t, text), nt_ready(&t), use_font(l, &t);
        u8 *b = malloc(strlen(text) + 1);
        struct nline *ln = malloc(2000 * sizeof(*ln));
        if (!b || !ln) abort();
        int n = nt_code(&t, text, b, strlen(text)), k = nt_wrap(&t, b, n, size, x1 - x0 - 2 * w - 6, ln, 2000),
            q = pd_int(pd_get(d, l->a, "Q"), 0);
        tx_f(s, "q\n"), OP(s, "re", x0 + w, y0 + w, MAX(0, x1 - x0 - 2 * w), MAX(0, y1 - y0 - 2 * w)), DO(s, "W n"),
            DO(s, "BT");
        tx_add(s, col, strlen(col)), tx_f(s, "/F1 "), OP(s, "Tf", size);
        float y = y1 - w - 3 - size * .93f, px = 0, py = 0;
        for (int i = 0; i < k; i++, y -= size * 1.17f) {
            float x = x0 + w + 3 + (q ? (x1 - x0 - 2 * w - 6 - ln[i].w) * (q == 1 ? .5f : 1) : 0);
            if (y < y0 - size) break;
            OP(s, "Td", x - px, y - py), px = x, py = y;
            show(l, b + ln[i].a, ln[i].b - ln[i].a);
        }
        DO(s, "ET"), DO(s, "Q");
        free(b), free(ln), nt_end(&t);
    }
    free(text);
}

static void sticker(struct look *l) {  // a note to be opened
    struct text *s = &l->s;
    float x = l->r[0], y = l->r[3] - 18;
    wider(l, x, y, 1), wider(l, x + 20, y + 18, 1);
    if (!hue(l, pd_get(l->d, l->a, "C"), false)) DO(s, "1 .84 .25 rg");
    DO(s, ".25 G .8 w 1 j 1 J");
    round_box(s, x + 1, y + 5, x + 19, y + 17.5f, 2.5f), DO(s, "B");
    OP(s, "m", x + 5, y + 5), OP(s, "l", x + 5, y + 1), OP(s, "l", x + 9.5f, y + 5), DO(s, "B");
    for (int i = 0; i < 3; i++)
        OP(s, "m", x + 4.5f, y + 14 - 3 * i), OP(s, "l", x + (i == 2 ? 11.5f : 15.5f), y + 14 - 3 * i);
    DO(s, "S");
}

static void clip_icon(struct look *l) {  // a file hangs on the page
    struct text *s = &l->s;
    float x = (l->r[0] + l->r[2]) / 2 - 7, y = (l->r[1] + l->r[3]) / 2 - 10;
    wider(l, x, y, 2), wider(l, x + 14, y + 20, 2);
    if (!hue(l, pd_get(l->d, l->a, "C"), true)) DO(s, ".2 .3 .5 RG");
    DO(s, "1.4 w 1 J 1 j");
    OP(s, "m", x + 10, y + 14), OP(s, "l", x + 10, y + 6), OP(s, "c", x + 10, y + 2, x + 4, y + 2, x + 4, y + 6),
        OP(s, "l", x + 4, y + 15);
    OP(s, "c", x + 4, y + 20, x + 13, y + 20, x + 13, y + 15), OP(s, "l", x + 13, y + 5),
        OP(s, "c", x + 13, y - 2, x + 1, y - 2, x + 1, y + 5), OP(s, "l", x + 1, y + 13);
    DO(s, "S");
}

static void stamp(struct look *l) {
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    const char *name = pd_name(pd_get(d, l->a, "Name"));
    char b[80] = "";
    int k = 0;
    for (const char *p = *name ? name : "Draft"; *p && k < 70; p++) {  // NotApproved
        if (p > name && isupper((u8)*p) && islower((u8)p[-1])) b[k++] = ' ';
        b[k++] = toupper((u8)*p);
    }
    b[k] = 0;
    float w = l->r[2] - l->r[0], h = l->r[3] - l->r[1], pen = clampf(h * .06f, .5f, 4);
    if (w < 4 || h < 4) return;
    if (!hue(l, pd_get(d, l->a, "C"), true)) DO(s, ".78 .1 .1 RG");
    OP(s, "w", pen), round_box(s, l->r[0] + pen, l->r[1] + pen, l->r[2] - pen, l->r[3] - pen, MIN(h, w) * .15f),
        DO(s, "S");
    struct ntext t;
    nt_begin(&t, d, "Helvetica", true, false), nt_scan(&t, b), nt_ready(&t), use_font(l, &t);
    float size = h * .6f, tw = nt_width(&t, (u8 *)b, k, size);
    if (tw > w * .86f) size *= w * .86f / tw, tw = w * .86f;
    if (!hue(l, pd_get(d, l->a, "C"), false)) DO(s, ".78 .1 .1 rg");
    tx_f(s, "BT /F1 "), OP(s, "Tf", size), OP(s, "Td", l->r[0] + (w - tw) / 2, l->r[1] + (h - size * .72f) / 2);
    show(l, (u8 *)b, k), DO(s, "ET");
    nt_end(&t);
}

static void caret(struct look *l) {
    struct text *s = &l->s;
    float x0 = l->r[0], x1 = l->r[2], y0 = l->r[1], y1 = l->r[3], x = (x0 + x1) / 2;
    if (!hue(l, pd_get(l->d, l->a, "C"), false)) DO(s, "0 0 1 rg");
    OP(s, "m", x0, y0), OP(s, "c", x, y0, x, y0 + (y1 - y0) * .6f, x, y1),
        OP(s, "c", x, y0 + (y1 - y0) * .6f, x, y0, x1, y0), DO(s, "f");
}

static bool frame(struct look *l) {  // a link: only when the file wants one
    struct pdfin *d = l->d;
    if (pd_get(d, l->a, "BS")->t != O_DICT && pd_get(d, l->a, "Border")->t != O_ARR) return false;
    size_t was = l->s.n;
    const struct obj *c = pd_get(d, l->a, "C");
    if (c->t == O_ARR && !c->n) return false;
    if (!hue(l, c, true)) DO(&l->s, "0 G");
    float w = border(l, 1);
    if (w <= 0) {
        l->s.n = was;
        return false;
    }
    wider(l, l->r[0], l->r[1], w), wider(l, l->r[2], l->r[3], w);
    if (pd_is(pd_get(d, pd_get(d, l->a, "BS"), "S"), "U"))
        OP(&l->s, "m", l->r[0], l->r[1]), OP(&l->s, "l", l->r[2], l->r[1]);
    else OP(&l->s, "re", l->r[0], l->r[1], l->r[2] - l->r[0], l->r[3] - l->r[1]);
    DO(&l->s, "S");
    return true;
}

// ---- fields of forms ------------------------------------------------------------------------------------------------
const struct obj *field_up(struct pdfin *d, const struct obj *a, const char *key) {
    const struct obj *v = pd_up(d, a, key);
    if (v->t == O_NULL) v = pd_get(d, pd_get(d, pd_get(d, &d->trailer, "Root"), "AcroForm"), key);
    return v;
}

bool field_makes_look(struct pdfin *d) {
    const struct obj *n = pd_get(d, pd_get(d, pd_get(d, &d->trailer, "Root"), "AcroForm"), "NeedAppearances");
    return n->t == O_BOOL && n->v;
}

static void sign(struct look *l, char c, float x0, float y0, float x1, float y1) {  // the mark in a box
    struct text *s = &l->s;
    float z = MIN(x1 - x0, y1 - y0), x = (x0 + x1 - z) / 2, y = (y0 + y1 - z) / 2;
#define AT(a, b) x + z *(a), y + z *(b)
    if (c == 'l') ellipse(s, AT(.25f, .25f), AT(.75f, .75f)), DO(s, "f");
    else if (c == 'n') OP(s, "re", AT(.2f, .2f), z * .6f, z * .6f), DO(s, "f");
    else if (c == 'u')
        OP(s, "m", AT(.5f, .12f)), OP(s, "l", AT(.88f, .5f)), OP(s, "l", AT(.5f, .88f)), OP(s, "l", AT(.12f, .5f)),
            DO(s, "f");
    else if (c == 'H') {
        for (int i = 0; i < 10; i++) {
            float w = i * (float)M_PI / 5, r = i & 1 ? .17f : .42f, a = .5f + sinf(w) * r, b = .48f + cosf(w) * r;
            if (i) OP(s, "l", AT(a, b));
            else OP(s, "m", AT(a, b));
        }
        DO(s, "f");
    } else if (c == '8') {
        OP(s, "w", z * .12f), DO(s, "1 J");
        OP(s, "m", AT(.22f, .22f)), OP(s, "l", AT(.78f, .78f)), OP(s, "m", AT(.22f, .78f)), OP(s, "l", AT(.78f, .22f)),
            DO(s, "S");
    } else {
        OP(s, "m", AT(.14f, .46f)), OP(s, "c", AT(.24f, .5f), AT(.3f, .42f), AT(.37f, .3f)),
            OP(s, "c", AT(.5f, .56f), AT(.66f, .76f), AT(.86f, .9f));
        OP(s, "c", AT(.68f, .66f), AT(.5f, .38f), AT(.4f, .1f)),
            OP(s, "c", AT(.36f, .1f), AT(.32f, .08f), AT(.28f, .1f)),
            OP(s, "c", AT(.24f, .26f), AT(.2f, .38f), AT(.14f, .46f)), DO(s, "f");
    }
#undef AT
}

static void field(struct look *l) {
    struct pdfin *d = l->d;
    struct text *s = &l->s;
    const struct obj *mk = pd_get(d, l->a, "MK"), *v = pd_up(d, l->a, "V");
    const char *ft = pd_name(pd_up(d, l->a, "FT"));
    int ff = pd_int(pd_up(d, l->a, "Ff"), 0);
    float x0 = l->r[0], y0 = l->r[1], x1 = l->r[2], y1 = l->r[3], bw = 0;
    int turn = ((pd_int(pd_get(d, mk, "R"), 0) % 360) + 360) % 360;
    bool btn = !strcmp(ft, "Btn"), round = btn && ff & 0x8000;
    char style = 'S', col[80], font[64], mark[8] = "";
    const char *bs = pd_name(pd_get(d, pd_get(d, l->a, "BS"), "S"));
    if (*bs) style = *bs;
    pd_str(pd_get(d, mk, "CA"), mark, sizeof(mark));
    if (round && *mark && *mark != 'l') round = false;
    if (turn) {  // the text stands on its side
        float w = x1 - x0, h = y1 - y0;
        tx_f(s, "q\n");
        if (turn == 90) OP(s, "cm", 0, 1, -1, 0, x1, y0), x1 = h, y1 = w;
        else if (turn == 180) OP(s, "cm", -1, 0, 0, -1, x1, y1), x1 = w, y1 = h;
        else OP(s, "cm", 0, -1, 1, 0, x0, y1), x1 = h, y1 = w;
        x0 = y0 = 0;
    }
    tx_f(s, "q\n");
    if (hue(l, pd_get(d, mk, "BG"), false)) {
        if (round) ellipse(s, x0, y0, x1, y1);
        else OP(s, "re", x0, y0, x1 - x0, y1 - y0);
        DO(s, "f");
    }
    if (hue(l, pd_get(d, mk, "BC"), true)) {
        bw = border(l, 1);
        float h = bw / 2;
        if (bw > 0 && style == 'U') OP(s, "m", x0, y0 + h), OP(s, "l", x1, y0 + h), DO(s, "S");
        else if (bw > 0) {
            if (round) ellipse(s, x0 + h, y0 + h, x1 - h, y1 - h);
            else OP(s, "re", x0 + h, y0 + h, x1 - x0 - bw, y1 - y0 - bw);
            DO(s, "S");
        }
        if ((style == 'B' || style == 'I') && bw > 0) bw *= 2;
    }
    DO(s, "Q");
    style_of(d, field_up(d, l->a, "DA"), col, sizeof(col), font, sizeof(font), &(float){ 0 });
    float size;
    style_of(d, field_up(d, l->a, "DA"), col, sizeof(col), font, sizeof(font), &size);
    font_real(d, font, sizeof(font));
    float w = x1 - x0, h = y1 - y0;
    if (btn && !(ff & 0x10000)) {
        const struct obj *as = pd_get(d, l->a, "AS");
        if (as->t != O_NAME) as = v;
        if (as->t == O_NAME && strcmp(as->s, "Off")) {
            tx_f(s, "q\n"), tx_add(s, col, strlen(col));
            if (*mark == '8' || *mark == 'l' || !*mark) {
                char up[80];
                snprintf(up, sizeof(up), "%s", col);
                char *e = strrchr(up, ' ');
                for (; e && *e; e++) *e = toupper((u8)*e);
                tx_add(s, up, strlen(up));
            }
            sign(l, *mark ? *mark : ff & 0x8000 ? 'l' : '4', x0 + bw, y0 + bw, x1 - bw, y1 - bw), DO(s, "Q");
        }
    } else if (btn || !strcmp(ft, "Tx") || !strcmp(ft, "Ch")) {
        const struct obj *opt = pd_up(d, l->a, "Opt");
        bool list = !strcmp(ft, "Ch") && !(ff & 0x20000), many = !strcmp(ft, "Tx") && ff & 0x1000,
             comb = !strcmp(ft, "Tx") && ff & 0x1000000 && !(ff & 0x3000);
        char *text = words_of(d, btn ? pd_get(d, mk, "CA") : v->t == O_ARR ? pd_at(d, v, 0) : v);
        struct ntext t;
        nt_begin(&t, d, font, false, false);
        int q = btn ? 1 : pd_int(field_up(d, l->a, "Q"), 0), limit = pd_int(pd_up(d, l->a, "MaxLen"), 0);
        if (!strcmp(ft, "Ch") && !list && opt->t == O_ARR)  // the value stands for a line of the list
            for (int i = 0; i < opt->n; i++) {
                const struct obj *o = pd_at(d, opt, i);
                if (o->t != O_ARR || o->n < 2) continue;
                char *key = words_of(d, pd_at(d, o, 0));
                bool same = !strcmp(key, text);
                free(key);
                if (!same) continue;
                free(text), text = words_of(d, pd_at(d, o, 1));
                break;
            }
        if (!strcmp(ft, "Tx") && ff & 0x2000)
            for (char *p = text; *p; p++) *p = '*';
        if (!many && !list)
            for (char *p = text; *p; p++)
                if (*p == '\n') *p = ' ';
        if (list && opt->t == O_ARR)
            for (int i = 0; i < opt->n && i < 2000; i++) {
                const struct obj *o = pd_at(d, opt, i);
                char *line = words_of(d, o->t == O_ARR ? pd_at(d, o, 1) : o);
                nt_scan(&t, line), free(line);
            }
        nt_scan(&t, text), nt_ready(&t), use_font(l, &t);
        u8 *b = malloc(strlen(text) + 1);
        if (!b) abort();
        int n = nt_code(&t, text, b, strlen(text));
        tx_f(s, "q\n"), OP(s, "re", x0 + bw, y0 + bw, MAX(0, w - 2 * bw), MAX(0, h - 2 * bw)), DO(s, "W n");
        if (list && opt->t == O_ARR) {
            if (size < 1) size = 12;
            const struct obj *is = pd_up(d, l->a, "I");
            float y = y1 - bw - 1, lead = size * 1.17f;
            for (int i = MAX(0, pd_int(pd_up(d, l->a, "TI"), 0)); i < opt->n && y > y0; i++, y -= lead) {
                const struct obj *o = pd_at(d, opt, i);
                char *line = words_of(d, o->t == O_ARR ? pd_at(d, o, 1) : o),
                     *key = words_of(d, o->t == O_ARR ? pd_at(d, o, 0) : o);
                bool on = false;
                for (int k = 0; is->t == O_ARR && k < is->n; k++) on |= pd_int(pd_at(d, is, k), -1) == i;
                for (int k = 0; is->t != O_ARR && k < (v->t == O_ARR ? v->n : 1); k++) {
                    char *one = words_of(d, v->t == O_ARR ? pd_at(d, v, k) : v);
                    on |= *one && !strcmp(one, key), free(one);
                }
                if (on) DO(s, ".6 .76 .86 rg"), OP(s, "re", x0 + bw, y - lead, w - 2 * bw, lead), DO(s, "f");
                u8 *lb = malloc(strlen(line) + 1);
                if (!lb) abort();
                int ln = nt_code(&t, line, lb, strlen(line));
                DO(s, "BT"), tx_add(s, col, strlen(col)), tx_f(s, "/F1 "), OP(s, "Tf", size),
                    OP(s, "Td", x0 + bw + 2, y - size * .9f), show(l, lb, ln), DO(s, "ET");
                free(lb), free(line), free(key);
            }
        } else if (n) {
            float room = MAX(1, w - 2 * MAX(bw, 1) - 2);
            DO(s, "BT"), tx_add(s, col, strlen(col));
            if (many) {
                struct nline *ln = malloc(1000 * sizeof(*ln));
                if (!ln) abort();
                bool own = size < 1;
                int k;
                if (own) size = 12;
                while ((k = nt_wrap(&t, b, n, size, room - 2, ln, 1000)) * size * 1.17f > h - 2 * bw - 2 && own &&
                    size > 4)
                    size -= .5f;
                tx_f(s, "/F1 "), OP(s, "Tf", size);
                float y = y1 - bw - 2 - size * .93f, px = 0, py = 0;
                for (int i = 0; i < k && y > y0 - size; i++, y -= size * 1.17f) {
                    float x = x0 + MAX(bw, 1) + 2 + (q ? (room - 2 - ln[i].w) * (q == 1 ? .5f : 1) : 0);
                    OP(s, "Td", x - px, y - py), px = x, py = y;
                    show(l, b + ln[i].a, ln[i].b - ln[i].a);
                }
                free(ln);
            } else {
                if (size < 1) {
                    size = clampf((h - 2 * bw) * .67f, 4, 144);
                    if (comb && limit > 0) size = MIN(size, w / limit * 1.3f);
                    float tw = nt_width(&t, b, n, size);
                    if (!comb && tw > room) size = MAX(4, size * room / tw);
                }
                float y = y0 + (h - size * .742f) / 2;
                tx_f(s, "/F1 "), OP(s, "Tf", size);
                if (comb && limit > 0) {
                    float cell = w / limit, px = 0;
                    int first = q == 2 ? limit - n : q == 1 ? (limit - n) / 2 : 0;
                    for (int i = 0; i < n && i < limit; i++) {
                        float x = x0 + (i + MAX(first, 0) + .5f) * cell - nt_width(&t, b + i, 1, size) / 2;
                        OP(s, "Td", x - px, i ? 0 : y), px = x, show(l, b + i, 1);
                    }
                } else {
                    float tw = nt_width(&t, b, n, size);
                    OP(s, "Td", x0 + MAX(bw, 1) + 1 + (q ? MAX(0, room - tw) * (q == 1 ? .5f : 1) : 0), y),
                        show(l, b, n);
                }
            }
            DO(s, "ET");
        }
        DO(s, "Q");
        free(b), free(text), nt_end(&t);
    }
    if (turn) DO(s, "Q");
}

struct change *note_look(struct pdfin *d, const struct obj *a, int num) {
    struct look l = { .d = d, .a = a, .alpha = 1 };
    const char *k = pd_name(pd_get(d, a, "Subtype"));
    float *r = l.r;
    if (pd_floats(d, pd_get(d, a, "Rect"), r, 4) < 4) return NULL;
    for (int i = 0; i < 2; i++) {
        float lo = MIN(r[i], r[i + 2]), hi = MAX(r[i], r[i + 2]);
        r[i] = clampf(lo, -1e6f, 1e6f), r[i + 2] = clampf(hi, -1e6f, 1e6f);
    }
    // words on a page that is shown turned stand upright all the same: they are written along the other side of the box
    int turn = !strcmp(k, "FreeText") || !strcmp(k, "Stamp")
        ? ((pd_int(pd_get(d, a, "Rotate"), 0) % 360 + 360) % 360) / 90
        : 0;
    float at[4];
    memcpy(at, r, sizeof(at));
    if (turn)
        r[2] = turn & 1 ? at[3] - at[1] : at[2] - at[0], r[3] = turn & 1 ? at[2] - at[0] : at[3] - at[1],
        r[0] = r[1] = 0;
    memcpy(l.b, r, sizeof(l.b));
    l.alpha = clampf(pd_num(pd_get(d, a, "CA"), 1), 0, 1);
    if (!strcmp(k, "Highlight")) l.multiply = true, marks(&l, 'h');
    else if (!strcmp(k, "Underline")) marks(&l, 'u');
    else if (!strcmp(k, "StrikeOut")) marks(&l, 's');
    else if (!strcmp(k, "Squiggly")) marks(&l, 'z');
    else if (!strcmp(k, "Ink")) ink(&l);
    else if (!strcmp(k, "Line")) lines(&l, false, true);
    else if (!strcmp(k, "PolyLine")) lines(&l, false, false);
    else if (!strcmp(k, "Polygon")) lines(&l, true, false);
    else if (!strcmp(k, "Square")) round_or_square(&l, false);
    else if (!strcmp(k, "Circle")) round_or_square(&l, true);
    else if (!strcmp(k, "FreeText")) free_text(&l);
    else if (!strcmp(k, "Text")) sticker(&l);
    else if (!strcmp(k, "FileAttachment")) clip_icon(&l);
    else if (!strcmp(k, "Stamp")) stamp(&l);
    else if (!strcmp(k, "Caret")) caret(&l);
    else if (!strcmp(k, "Link")) frame(&l);
    else if (!strcmp(k, "Widget")) field(&l);
    struct change *c = NULL;
    if (l.s.n) {
        struct text t = { 0 }, all = { 0 };
        tx_f(&t, "<</Type/XObject/Subtype/Form/BBox["), nums(&t, 4, l.b), tx_f(&t, "]");
        if (turn)
            tx_f(&t, "/Matrix["),
                nums(&t, 6,
                    turn == 1       ? (float[]){ 0, 1, -1, 0, at[2], at[1] }
                        : turn == 2 ? (float[]){ -1, 0, 0, -1, at[2], at[3] }
                                    : (float[]){ 0, -1, 1, 0, at[0], at[3] }),
                tx_f(&t, "]");
        tx_f(&t, "/Resources<<");
        if (l.font.n) tx_f(&t, "/Font<</F1 "), tx_add(&t, l.font.s, l.font.n), tx_f(&t, ">>");
        if (l.multiply || l.alpha < .999f) {
            tx_f(&t, "/ExtGState<</G<</Type/ExtGState%s/CA ", l.multiply ? "/BM/Multiply" : "");
            tx_num(&t, l.alpha), tx_f(&t, "/ca "), tx_num(&t, l.alpha), tx_f(&t, ">>>>");
            tx_f(&all, "/G gs\n");
        }
        tx_f(&t, ">>>>"), tx_add(&all, l.s.s, l.s.n);
        c = pd_make(d, num, t.s, t.n, all.s, all.n);
        free(t.s), free(all.s);
    }
    free(l.s.s), free(l.font.s);
    return c;
}
