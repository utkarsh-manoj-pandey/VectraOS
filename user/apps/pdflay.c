// SPDX-License-Identifier: GPL-3.0-or-later
// Finds out what a page of a PDF file says. The file only tells where letters, lines and pictures are; which of them
// are a paragraph, a column, a table or a drawing is seen from their places here, the way a reader sees it:
//  - letters come as pieces of lines (pdftext.c), lines and shapes from the painter
//  - lines that cross make tables, thin ones below letters underline them, the rest belongs to drawings
//  - free room that goes down between pieces divides columns, or the columns of a table without lines
//  - lines below each other become paragraphs, unless their spacing, size, indentation or length says otherwise
#include "pdfdoc.h"
#include "pdfedit.h"
#include "pdfnav.h"

enum { MK_LEVEL, MK_PLUMB, MK_BOX, MK_INK, MK_PIC, MK_SMALL };  // a level or upright line, a filled box, other shapes
struct mark {
    u8 kind;
    bool used, dot, frame, round, filled, plain, hard, mask, solid;  // solid: nothing below it can be seen
    float x0, y0, x1, y1, w;
    u32 rgb;
    int at, num;  // which one on the page; the object of a picture
    float mx, my;
    int comp;
};
struct seg {  // lines of the same kind that touch, put together. at: the place across, a..b along
    float at, a, b, w;
    u32 rgb;
    bool soft, used;  // soft: the edge of a coloured box
    int comp;
};
struct look {  // of a letter, besides its font
    u32 hi;
    u16 link;
    u8 fl;
};
struct piece {  // letters next to each other, no wide room between them
    int a, n;
    float x0, y0, x1, y1, base, size;
    u8 turn;
    bool gone, bold, mono, slant, small;
    int letters, row;
    float col, lim;  // it is the start of a line in a column that begins here; the column on its right does
    struct piece *next;
};
struct item {  // something that takes room on the page
    float x0, y0, x1, y1;
    struct piece *p;
    struct pblock *b;
};
struct blist {
    struct pblock *b;
    int n, c;
};
struct work {
    struct pdfin *d;
    int page, turn;
    unsigned what;
    const struct pbbook *bk;
    struct ptext *t;
    struct pbpage *o;
    float w, h, body, lead;
    struct mark *m;
    int nm, cm, count;
    struct look *k;
    struct piece **p;
    int np, cp;
    struct mem mem;
    struct blist *to;
    int flow;
    bool many;
    float pic;        // dots per point of drawings
    float (*fig)[4];  // panels with a chart or drawing
    int nfig;
    struct thing *th;  // slides: everything that is painted
    int nth, cth;
    bool *signs;  // fonts of signs: + and = in formulas
    bool prose;   // the text of the file is not written like on a typewriter: where it is, every line stands for itself
};
#define NEW(w, type) ((type *)mem_get(&(w)->mem, sizeof(type)))

static bool white(u32 c) { return (c >> 16 & 255) > 247 && (c >> 8 & 255) > 247 && (c & 255) > 247; }
static int cmp_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

// ---- what is painted ------------------------------------------------------------------------------------------------
static struct mark *mark_add(struct work *w, struct mark m) {
    if (w->nm >= 60000) {
        w->many = true;
        return NULL;
    }
    if (w->nm == w->cm && !(w->m = realloc(w->m, (w->cm = w->cm * 2 + 200) * sizeof(*w->m)))) abort();
    m.at = w->count;
    w->m[w->nm] = m;
    return &w->m[w->nm++];
}

static void line_add(
    struct work *w, const struct prshape *s, float x0, float y0, float x1, float y1, float wide, u32 rgb) {
    if (s->cut) x0 = MAX(x0, s->box[0]), y0 = MAX(y0, s->box[1]), x1 = MIN(x1, s->box[2]), y1 = MIN(y1, s->box[3]);
    if (x1 < x0 || y1 < y0) return;
    float lx = x1 - x0, ly = y1 - y0;
    struct mark m = { .x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1, .w = wide, .rgb = rgb, .dot = MAX(lx, ly) < 3 };
    if (lx >= ly || m.dot) m.kind = MK_LEVEL, m.y0 = m.y1 = (y0 + y1) / 2, mark_add(w, m);
    m.y0 = y0, m.y1 = y1;
    if (ly > lx || m.dot) m.kind = MK_PLUMB, m.x0 = m.x1 = (x0 + x1) / 2, mark_add(w, m);
}

struct trail {  // one part of a path
    float x[6], y[6];
    int n;
    bool straight, square, shut;
    float b[4];
    int lines;
};

static void trail_end(struct work *w, const struct prshape *s, struct trail *t, float *ink) {
    float lx = t->b[2] - t->b[0], ly = t->b[3] - t->b[1];
    bool fill = s->fill && s->fa > .03f, stroke = s->stroke && s->sa > .03f, box = false;
    if (!t->lines) return;
    if (t->straight && t->square &&
        (t->n == 4 || (t->n == 5 && fabsf(t->x[4] - t->x[0]) < .6f && fabsf(t->y[4] - t->y[0]) < .6f)))
        box = true;
    if (fill && stroke && white(s->rgb)) fill = box;
    float wide = s->pen ? MAX(s->pen->w * mat_scale(s->m), .3f) : 0;
    if (box) {
        float lo = MIN(lx, ly), hi = MAX(lx, ly);
        struct mark m = { .kind = MK_BOX,
            .x0 = t->b[0],
            .y0 = t->b[1],
            .x1 = t->b[2],
            .y1 = t->b[3],
            .rgb = s->rgb,
            .hard = s->hard && s->fa >= .999f && !s->rgb,
            .solid = fill && !s->hard && s->fa > .98f };
        if (s->cut)
            m.x0 = MAX(m.x0, s->box[0]), m.y0 = MAX(m.y0, s->box[1]), m.x1 = MIN(m.x1, s->box[2]),
            m.y1 = MIN(m.y1, s->box[3]);
        if (m.x1 <= m.x0 && m.y1 <= m.y0) return;
        if (fill && s->fa < .98f && !s->hard) {  // seen through: the colour as it looks on paper
            int c[3];
            for (int i = 0; i < 3; i++) c[i] = 255 - (255 - (int)(s->rgb >> (16 - 8 * i) & 255)) * s->fa;
            m.rgb = c[0] << 16 | c[1] << 8 | c[2];
        }
        if (fill && (lo <= 2.2f || (lo <= 5 && hi >= 15 * lo)))
            line_add(w, s, t->b[0], t->b[1], t->b[2], t->b[3], lo, m.rgb), fill = false;
        if ((fill || stroke) && hi <= 17 && lo >= 1.4f && hi < lo * 1.6f) {
            struct mark q = m;
            q.kind = MK_SMALL, q.filled = fill && !white(s->rgb);
            mark_add(w, q);
        }
        if (fill) {
            m.frame = stroke;
            mark_add(w, m);
        }
        if (stroke) {
            u32 c = s->srgb;
            line_add(w, s, t->b[0], t->b[1], t->b[2], t->b[1], wide, c),
                line_add(w, s, t->b[0], t->b[3], t->b[2], t->b[3], wide, c);
            line_add(w, s, t->b[0], t->b[1], t->b[0], t->b[3], wide, c),
                line_add(w, s, t->b[2], t->b[1], t->b[2], t->b[3], wide, c);
        }
        return;
    }
    if (t->straight && t->square && stroke && !fill && t->n <= 6) {  // a line, or a corner made of lines
        for (int i = 0; i + 1 < t->n; i++)
            line_add(w, s, MIN(t->x[i], t->x[i + 1]), MIN(t->y[i], t->y[i + 1]), MAX(t->x[i], t->x[i + 1]),
                MAX(t->y[i], t->y[i + 1]), wide, s->srgb);
        return;
    }
    if (!fill && !stroke) return;
    if (fill && !stroke && white(s->rgb) && !s->hard) return;
    if (MAX(lx, ly) <= 17 && MIN(lx, ly) >= 1.4f &&
        MAX(lx, ly) < 1.6f * MIN(lx, ly)) {  // a dot in front of a line, perhaps
        struct mark q = { .kind = MK_SMALL,
            .x0 = t->b[0],
            .y0 = t->b[1],
            .x1 = t->b[2],
            .y1 = t->b[3],
            .rgb = fill ? s->rgb : s->srgb,
            .round = true,
            .filled = fill };
        mark_add(w, q);
        return;
    }
    ink[0] = MIN(ink[0], t->b[0]), ink[1] = MIN(ink[1], t->b[1]), ink[2] = MAX(ink[2], t->b[2]),
    ink[3] = MAX(ink[3], t->b[3]);
}

static void keep_shape(struct work *w, const struct prshape *s);
static void keep_picture(struct work *w, const struct prpic *p);

static bool on_shape(void *arg, const struct prshape *s) {
    struct work *w = arg;
    w->count++;
    if (w->what & PBW_SLIDE) keep_shape(w, s);
    float ink[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
    if (!s->p) {
        mark_add(w,
            (struct mark){
                .kind = MK_INK, .x0 = s->box[0], .y0 = s->box[1], .x1 = s->box[2], .y1 = s->box[3], .hard = true });
        return false;
    }
    if ((!s->fill || s->fa < .03f) && (!s->stroke || s->sa < .03f)) return false;
    struct trail t = { .n = 0 };
    const float *v = s->p->v;
    float x = 0, y = 0, sx = 0, sy = 0;
    for (int i = 0; i <= s->p->n; i++) {
        int op = i < s->p->n ? s->p->op[i] : P_M, n = op == P_C ? 3 : op == P_Q ? 2 : 1;
        if (op == P_M) {
            if (i) trail_end(w, s, &t, ink);
            if (i == s->p->n) break;
            mat_pt(s->m, v[0], v[1], &x, &y), v += 2, sx = x, sy = y;
            t = (struct trail){ .x = { x }, .y = { y }, .n = 1, .straight = true, .square = true, .b = { x, y, x, y } };
            continue;
        }
        float a = sx, b = sy;
        if (op == P_Z) {
            t.shut = true;
            if (fabsf(a - x) < .01f && fabsf(b - y) < .01f) continue;
        } else {
            for (int k = 0; k < n; k++, v += 2) {
                mat_pt(s->m, v[0], v[1], &a, &b);
                t.b[0] = MIN(t.b[0], a), t.b[1] = MIN(t.b[1], b), t.b[2] = MAX(t.b[2], a), t.b[3] = MAX(t.b[3], b);
            }
            if (n > 1) t.straight = false;
        }
        if (fabsf(a - x) > .6f && fabsf(b - y) > .6f) t.square = false;
        if (t.n < 6) t.x[t.n] = a, t.y[t.n] = b;
        else t.straight = false;
        t.n++, t.lines++;
        x = a, y = b;
    }
    if (ink[2] >= ink[0]) {
        struct mark m = { .kind = MK_INK,
            .x0 = MAX(ink[0], s->box[0]),
            .y0 = MAX(ink[1], s->box[1]),
            .x1 = MIN(ink[2], s->box[2]),
            .y1 = MIN(ink[3], s->box[3]),
            .rgb = s->fill ? s->rgb : s->srgb,
            .hard = s->hard };
        if (m.x1 >= m.x0 && m.y1 >= m.y0) mark_add(w, m);
    }
    return false;
}

static bool on_picture(void *arg, const struct prpic *p) {
    struct work *w = arg;
    w->count++;
    if (w->what & PBW_SLIDE) keep_picture(w, p);
    float lx = p->box[2] - p->box[0], ly = p->box[3] - p->box[1];
    if (MIN(lx, ly) < 2.2f) {  // a line, made with a picture
        if (MAX(lx, ly) > 6) {
            struct prshape s = { .m = p->m };
            line_add(w, &s, p->box[0], p->box[1], p->box[2], p->box[3], MIN(lx, ly), p->mask ? p->rgb : 0x808080);
        }
        return false;
    }
    const float *m = p->m;
    mark_add(w,
        (struct mark){ .kind = MK_PIC,
            .x0 = p->box[0],
            .y0 = p->box[1],
            .x1 = p->box[2],
            .y1 = p->box[3],
            .num = p->num,
            .mx = m[4],
            .my = m[5],
            .plain =
                !p->cut && !p->hard && !p->mask && fabsf(m[1]) < .01f && fabsf(m[2]) < .01f && m[0] > 0 && m[3] < 0,
            .hard = p->hard,
            .mask = p->mask,
            .rgb = p->rgb });
    return false;
}

// ---- pictures
// ---------------------------------------------------------------------------------------------------------
struct only {  // of the pictures on a page, this one
    int num;
    float x, y;
    bool found;
};
static bool others(void *arg, const struct prpic *p) {
    struct only *o = arg;
    if (p->num == o->num && fabsf(p->m[4] - o->x) < 1.5f && fabsf(p->m[5] - o->y) < 1.5f) return o->found = true, false;
    return true;
}

static struct image *area(struct work *w, const float *b, float z, unsigned what, struct only *only) {
    struct prhook h = { .arg = only, .picture = others };
    struct prjob *j = pr_begin(
        w->d, w->page, z, w->turn, (w->what & PBW_WHOLE ? PR_NOTES : PR_NOTES | PR_FEW) | what, only ? &h : NULL);
    float zx = pr_w(j) / w->w, zy = pr_h(j) / w->h;
    if (only) only->x *= zx, only->y *= zy;
    int x0 = CLAMP((int)floorf(b[0] * zx + .02f), 0, pr_w(j)), y0 = CLAMP((int)floorf(b[1] * zy + .02f), 0, pr_h(j));
    int x1 = CLAMP((int)ceilf(b[2] * zx - .02f), 0, pr_w(j)), y1 = CLAMP((int)ceilf(b[3] * zy - .02f), 0, pr_h(j));
    struct image *m = x1 > x0 && y1 > y0 ? image_new(x1 - x0, y1 - y0) : NULL;
    int per = CLAMP((1 << 20) / MAX(x1 - x0, 1), 32, 2048);  // few strips: the page is read once for each of them
    if (m) pr_only(j, x0, x1);
    for (int y = y0; m && y < y1; y += per) pr_rows(j, y, MIN(per, y1 - y), m->px + (size_t)(y - y0) * m->w, m->w);
    pr_end(j);
    return m;
}

static bool photo_like(const struct image *m, bool *clear) {  // many colours, all of them opaque
    u32 seen[512] = { 0 };
    int n = 0, all = 0;
    size_t N = (size_t)m->w * m->h, step = MAX(1, N / 20000);
    *clear = false;
    for (size_t i = 0; i < N; i++)
        if (m->px[i] >> 24 != 255) {
            *clear = true;
            break;
        }
    for (size_t i = 0; i < N; i += step, all++) {
        u32 c = m->px[i] & 0xFCFCFC, h = (c * 2654435761u) >> 23;
        if (seen[h] != (c | 1)) seen[h] = c | 1, n++;
    }
    return !*clear && n > 700 && n > all / 25;
}

static struct pbpic *pack(struct image *m) {
    if (!m) return NULL;
    struct pbpic *p = calloc(1, sizeof(*p));
    if (!p) abort();
    bool clear;
    if (photo_like(m, &clear)) {
        p->data = image_jpeg(m, 88, &p->n);
        strcpy(p->ext, "jpg");
        image_free(m);
    } else {
        p->data = png_of(m, &p->n);
        strcpy(p->ext, "png");
    }
    if (!p->data) free(p), p = NULL;
    return p;
}

static struct pbpic *as_is(struct work *w, const struct obj *o) {  // a JPEG file that every program can show
    struct pdfin *d = w->d;
    const char *codec = NULL;
    const struct obj *parms = NULL, *cs = pd_get(d, o, "ColorSpace");
    int n = 0;
    if (pd_get(d, o, "SMask")->t == O_STREAM || pd_get(d, o, "Mask")->t != O_NULL || pd_get(d, o, "Decode")->t == O_ARR)
        return NULL;
    if (pd_is(cs, "DeviceRGB") || pd_is(cs, "RGB")) n = 3;
    else if (pd_is(cs, "DeviceGray") || pd_is(cs, "G")) n = 1;
    else if (cs->t == O_ARR && pd_is(pd_at(d, cs, 0), "ICCBased")) n = pd_int(pd_get(d, pd_at(d, cs, 1), "N"), 0);
    else if (cs->t == O_ARR && pd_is(pd_at(d, cs, 0), "CalRGB")) n = 3;
    else if (cs->t == O_ARR && pd_is(pd_at(d, cs, 0), "CalGray")) n = 1;
    if (n != 1 && n != 3) return NULL;
    struct flow *f = pd_flow(d, o, &codec, &parms);
    if (!f) return NULL;
    if (!codec || (strcmp(codec, "DCTDecode") && strcmp(codec, "DCT"))) {
        flow_close(f);
        return NULL;
    }
    size_t len = 0, cap = 65536;
    u8 *b = malloc(cap);
    for (int k; b && (k = f->read(f, b + len, cap - len)) > 0;) {
        len += k;
        if (len == cap && (cap >= 24u << 20 || !(b = realloc(b, cap *= 2)))) break;
    }
    flow_close(f);
    int iw, ih;
    // Adobe's mark: colours that are not those of a screen
    if (!b || len < 4 || len >= 24u << 20 || b[0] != 0xFF || b[1] != 0xD8 || !image_size(b, len, &iw, &ih)) {
        free(b);
        return NULL;
    }
    const u8 *ad = memmem(b, MIN(len, 4096), "Adobe", 5);
    if (ad && ad + 12 < b + len && ad[11] == 0 && n == 3) {
        free(b);
        return NULL;
    }
    struct pbpic *p = calloc(1, sizeof(*p));
    if (!p) abort();
    *p = (struct pbpic){ .data = b, .n = len, .ext = "jpg" };
    return p;
}

static struct pbpic *picture_of(struct work *w, const struct mark *k) {  // one picture, without what lies on it
    int pw = 0, ph = 0;
    if (k->num) {
        const struct obj *o = pd_load(w->d, k->num);
        if (k->plain) {
            struct pbpic *p = as_is(w, o);
            if (p) return p;
            o = pd_load(w->d, k->num);
        }
        pic_size(w->d, o, &pw, &ph);
    }
    float lx = k->x1 - k->x0, ly = k->y1 - k->y0, z = pw > 0 && k->plain ? MAX(pw / lx, ph / ly) : pw > 0 ? 3 : 2;
    z = clampf(z, 1, 300 / 72.f);
    while (lx * z * ly * z > 4e6f) z *= .9f;
    struct only o = { k->num, k->mx, k->my, false };
    return pack(area(w, (float[]){ k->x0, k->y0, k->x1, k->y1 }, z, PR_NOTEXT | PR_NOSHAPES | PR_CLEAR, &o));
}

static struct pbpic *drawing_of(struct work *w, const float *b, unsigned what) {
    float z = w->pic, lx = b[2] - b[0], ly = b[3] - b[1];
    while (lx * z * ly * z > (w->what & PBW_WHOLE ? 9e6f : 4e6f)) z *= .9f;
    return pack(area(w, b, z, what, NULL));
}

// ---- letters
// ------------------------------------------------------------------------------------------------------------
static int quarter(float ux, float uy) { return ux > .97f ? 0 : uy > .97f ? 1 : ux < -.97f ? 2 : uy < -.97f ? 3 : -1; }

static void measure(struct work *w, struct piece *p) {  // the box around its letters, most frequent size, look
    const struct pch *c = w->t->c;
    while (p->n && (c[p->a].u == ' ' || c[p->a].u == 0xA0)) p->a++, p->n--;
    while (p->n && (c[p->a + p->n - 1].u == ' ' || c[p->a + p->n - 1].u == 0xA0)) p->n--;
    p->x0 = p->y0 = 1e9f, p->x1 = p->y1 = -1e9f, p->letters = 0;
    float size[8], sum[8] = { 0 };
    int ns = 0, bold = 0, mono = 0;
    static const float UX[] = { 1, 0, -1, 0 }, UY[] = { 0, 1, 0, -1 };
    int q = p->turn & 3;
    for (int i = p->a; i < p->a + p->n; i++) {
        if (c[i].u == ' ' && c[i].flags & PT_ADDED) continue;
        float up = c[i].size * .8f, dn = -c[i].size * .22f;
        for (int k = 0; k < 4; k++) {
            float s = k & 1 ? c[i].w : 0, v = k & 2 ? up : dn, x = c[i].x + UX[q] * s + UY[q] * v,
                  y = c[i].y + UY[q] * s - UX[q] * v;
            p->x0 = MIN(p->x0, x), p->x1 = MAX(p->x1, x), p->y0 = MIN(p->y0, y), p->y1 = MAX(p->y1, y);
        }
        if (c[i].u == ' ') continue;
        p->letters++, bold += (c[i].flags & PT_BOLD) != 0, mono += (c[i].flags & PT_MONO) != 0;
        int k = 0;
        while (k < ns && fabsf(size[k] - c[i].size) > .3f) k++;
        if (k == ns && ns < 8) size[ns++] = c[i].size;
        if (k < 8) sum[k] += c[i].w + .1f;
    }
    int best = 0;
    for (int k = 1; k < ns; k++)
        if (sum[k] > sum[best]) best = k;
    p->size = ns ? size[best] : p->size;
    p->base = p->y1;
    for (int i = p->a; i < p->a + p->n; i++)
        if (c[i].u != ' ' && fabsf(c[i].size - p->size) <= .3f) {
            p->base = c[i].y;
            break;
        }
    p->bold = p->letters && bold >= p->letters * .9f, p->mono = p->letters && mono >= p->letters * .9f;
    if (!p->letters) p->gone = true;
}

static struct piece *piece_add(struct work *w, int a, int n, int turn, float size) {
    struct piece *p = NEW(w, struct piece);
    *p = (struct piece){ .a = a, .n = n, .turn = turn < 0 ? 0 : turn, .slant = turn < 0, .size = size };
    measure(w, p);
    if (p->gone) return p;
    if (w->np == w->cp && !(w->p = realloc(w->p, (w->cp = w->cp * 2 + 200) * sizeof(*w->p)))) abort();
    return w->p[w->np++] = p;
}

static struct piece *cut_piece(
    struct work *w, struct piece *p, int at) {  // letters from `at` on become a piece of their own
    int end = p->a + p->n;
    p->n = at - p->a;
    struct piece *q = piece_add(w, at, end - at, p->slant ? -1 : p->turn, p->size);
    measure(w, p);
    return q;
}

static int put_u8(char *o, u32 c) {
    if (c < 0x80) return o[0] = c, 1;
    if (c < 0x800) return o[0] = 0xC0 | c >> 6, o[1] = 0x80 | (c & 63), 2;
    if (c < 0x10000) return o[0] = 0xE0 | c >> 12, o[1] = 0x80 | (c >> 6 & 63), o[2] = 0x80 | (c & 63), 3;
    return o[0] = 0xF0 | c >> 18, o[1] = 0x80 | (c >> 12 & 63), o[2] = 0x80 | (c >> 6 & 63), o[3] = 0x80 | (c & 63), 4;
}

// the words of a line with # instead of numbers; num: the last number in there
static void rough(const struct ptext *t, int a, int n, char *o, int size, int *num) {
    int k = 0;
    bool was = false;
    if (num) *num = -1;
    for (int i = a; i < a + n && k + 5 < size; i++) {
        u32 c = t->c[i].u;
        if (c >= '0' && c <= '9') {
            if (num) *num = (was ? MIN(*num, 100000) * 10 : 0) + c - '0';
            if (!was) o[k++] = '#';
            was = true;
            continue;
        }
        was = false;
        if (c == ' ' || c == 0xA0) {
            if (k && o[k - 1] != ' ') o[k++] = ' ';
        } else k += put_u8(o + k, c);
    }
    while (k && o[k - 1] == ' ') k--;
    o[k] = 0;
}

// ---- tables
// -----------------------------------------------------------------------------------------------------------
static void leaf(struct work *w, struct item **it, int n, float x0, float x1);

static struct pblock *block_add(struct blist *l, struct pblock b) {
    if (l->n == l->c && !(l->b = realloc(l->b, (l->c = l->c * 2 + 8) * sizeof(*l->b)))) abort();
    l->b[l->n] = b;
    return &l->b[l->n++];
}

struct tcell {  // while the table is being made
    int r, c, span, down, letters;
    struct piece *list, **end;
    u32 shade;
};

static void cell_piece(struct tcell *k, struct piece *p) {
    if (!k->end) k->end = &k->list;
    p->next = NULL, *k->end = p, k->end = &p->next;
    p->gone = true;
    k->letters += p->letters;
}

static float middle(float *v, int n) { return qsort(v, n, sizeof(*v), cmp_float), v[n / 2]; }

static float agree(const float *v, int n, float mid) {
    int k = 0;
    for (int i = 0; i < n; i++) k += fabsf(v[i] - mid) <= 1.3f;
    return (float)k / n;
}

static bool amount(const char *s) {  // 1,250.00  -3 %  12 km
    int d = 0, l = 0;
    for (; *s; s++) d += isdigit((u8)*s) != 0, l += isalpha((u8)*s) != 0;
    return d && d >= l;
}
static void cell_aligns(struct work *w, struct pbtable *t,
    bool edges) {  // what one line in a cell cannot tell, the column does. edges: where the columns end is seen
    float *v = malloc((t->nc + 1) * 4 * sizeof(float)), *q = v + t->nc + 1, *z = q + t->nc + 1, *s = z + t->nc + 1;
    if (!v) abort();
    for (int c = 0; c < t->cols; c++) {
        int n = 0;
        float left = 1e9f, right = 0;
        for (int i = 0; i < t->nc; i++) {
            const struct pbcell *k = &t->c[i];
            if (k->col != c || k->span != 1) continue;
            for (int b = 0; b < k->nb; b++) {
                const struct pbpara *p = k->b[b].p;
                if (!p || p->turn) continue;
                float x0 = *p->mark ? p->x0 : p->text;
                left = MIN(left, p->x0), right = MAX(right, p->x1);
                if (p->lines == 1 && n < t->nc) v[n] = x0, q[n] = p->x1, z[n++] = (x0 + p->x1) / 2;
            }
        }
        int how = PB_LEFT;
        float l = left, r = right, fl = 1, fr = 0, fc = 0;
        if (n) {
            memcpy(s, v, n * sizeof(*s)), l = middle(s, n), fl = agree(v, n, l);
            memcpy(s, q, n * sizeof(*s)), r = middle(s, n), fr = agree(q, n, r);
            memcpy(s, z, n * sizeof(*s));
            float m = middle(s, n);
            fc = agree(z, n, m);
            if (n == 1) {
                float a = l - t->x[c], b = t->x[c + 1] - r;
                how = fabsf(a - b) < 3 && a > 9 ? PB_CENTER : b < 9 && a > b * 2 + 12 ? PB_RIGHT : PB_LEFT;
            } else if (n > 2 && fc >= .7f && fc > fl && fc > fr) how = PB_CENTER;
            else if (fl >= .7f && fr >= .7f) {  // all are as wide: the room at their sides tells
                float a = l - t->x[c], b = t->x[c + 1] - r;
                int yes = 0, no = 0;
                for (int i = 0; i < t->nc; i++)
                    if (t->c[i].col == c && t->c[i].nb && t->c[i].row && t->c[i].b[0].p)
                        amount(t->c[i].b[0].p->s) ? yes++ : no++;
                how = !edges                    ? (yes > no && c ? PB_RIGHT : PB_LEFT)
                    : fabsf(a - b) < 3 && a > 9 ? PB_CENTER
                    : a > b + 6                 ? PB_RIGHT
                                                : PB_LEFT;
            } else if (fl >= .7f && fl >= fr) how = PB_LEFT;
            else if (fr >= .65f && fr >= fc) how = PB_RIGHT;
            else if (fc >= .6f) how = PB_CENTER;
            else if (fr > fl) how = PB_RIGHT;
        }
        if (how == PB_LEFT && n > 1 && fl < .7f) l = left;
        for (int i = 0; i < t->nc; i++) {
            const struct pbcell *k = &t->c[i];
            if (k->col != c) continue;
            float a = t->x[c], b = t->x[MIN(c + k->span, t->cols)];
            for (int m = 0; m < k->nb; m++) {
                struct pbpara *p = k->b[m].p;
                if (!p || p->turn) continue;
                float x0 = *p->mark ? p->x0 : p->text, dl = x0 - a, dr = b - p->x1;
                int al = p->align;
                if (p->lines == 1) {
                    bool in = k->span == 1;
                    if (in && how == PB_LEFT && fabsf(x0 - l) < 2) al = PB_LEFT;
                    else if (in && how == PB_RIGHT && fabsf(p->x1 - r) < 2) al = PB_RIGHT;
                    else if (fabsf(dl - dr) < MAX(4, (b - a) * .04f) && dl > 8) al = PB_CENTER;
                    else if (in && how == PB_CENTER) al = PB_CENTER;
                    else if (dr < 9 && dl > dr * 2 + 14) al = PB_RIGHT;
                    else al = PB_LEFT;
                }
                p->align = al;
                p->right = 0;
                p->left = al == PB_LEFT || al == PB_JUSTIFY ? MAX(0,
                                                                  p->text -
                                                                      (k->span == 1 && how == PB_LEFT ? l
                                                                              : left < 1e8f           ? MAX(left, a)
                                                                                                      : p->text))
                                                            : 0;
                if (p->left < 3 || p->left > (b - a) / 2) p->left = 0;
                if (al == PB_CENTER || al == PB_RIGHT) p->first = 0;
            }
        }
    }
    free(v);
    (void)w;
}

static struct pblock table_of(struct work *w, struct tcell *k, int nk, const float *xs, int cols, const float *ys,
    int rows, bool lines, bool edges, u32 rgb) {
    struct pbtable *t = calloc(1, sizeof(*t));
    if (!t || !(t->x = malloc((cols + 1) * sizeof(float))) || !(t->y = malloc((rows + 1) * sizeof(float))) ||
        !(t->c = calloc(nk, sizeof(*t->c))))
        abort();
    memcpy(t->x, xs, (cols + 1) * sizeof(float)), memcpy(t->y, ys, (rows + 1) * sizeof(float));
    t->rows = rows, t->cols = cols, t->nc = nk, t->lines = lines, t->rgb = rgb;
    struct blist *to = w->to;
    for (int i = 0; i < nk; i++) {
        struct pbcell *c = &t->c[i];
        *c = (struct pbcell){ .row = k[i].r, .col = k[i].c, .span = k[i].span, .down = k[i].down, .shade = k[i].shade };
        int n = 0;
        for (struct piece *p = k[i].list; p; p = p->next) n++;
        if (!n) continue;
        struct item *it = mem_get(&w->mem, n * sizeof(*it)), **v = mem_get(&w->mem, n * sizeof(*v));
        n = 0;
        for (struct piece *p = k[i].list; p; p = p->next)
            it[n] = (struct item){ p->x0, p->y0, p->x1, p->y1, p, NULL }, v[n] = &it[n], n++;
        struct blist l = { 0 };
        w->to = &l;
        leaf(w, v, n, xs[k[i].c], xs[k[i].c + k[i].span]);
        c->b = l.b, c->nb = l.n;
    }
    w->to = to;
    cell_aligns(w, t, edges);
    // the first row says what the columns are
    int full = 0, strong = 0, next = 0, filled = 0, dark = 0, also = 0;
    for (int i = 0; i < nk; i++) {
        bool all = t->c[i].nb > 0;
        for (int b = 0; b < t->c[i].nb; b++)
            if (t->c[i].b[b].p)
                for (int r = 0; r < t->c[i].b[b].p->nr; r++) all &= (t->c[i].b[b].p->r[r].fl & PB_BOLD) != 0;
        if (!t->c[i].row) full += t->c[i].nb > 0, strong += all, dark += t->c[i].shade != 0;
        else if (t->c[i].row == 1) filled += t->c[i].nb > 0, next += all, also += t->c[i].shade != 0;
    }
    t->head = rows > 1 && cols > 1 && full && filled && ((strong >= full && next < filled) || (dark >= full && !also));
    return (struct pblock){
        .kind = PB_TABLE, .flow = ++w->flow, .x0 = xs[0], .y0 = ys[0], .x1 = xs[cols], .y1 = ys[rows], .t = t
    };
}

static u32 shade_at(
    const struct work *w, float x0, float y0, float x1, float y1) {  // colour of the box painted last below a cell
    u32 c = 0;
    float all = MAX((x1 - x0) * (y1 - y0), 1), cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if (m->kind != MK_BOX || cx < m->x0 || cx > m->x1 || cy < m->y0 || cy > m->y1) continue;
        float a = (MIN(m->x1, x1) - MAX(m->x0, x0)) * (MIN(m->y1, y1) - MAX(m->y0, y0));
        if (a >= all * .55f) c = white(m->rgb) ? 0 : m->rgb ? m->rgb : 0x000001;
    }
    return c;
}

struct segs {
    struct seg *s;
    int n, c;
};
static void seg_add(struct segs *v, float at, float a, float b, float w, u32 rgb, bool soft) {
    if (v->n == v->c && !(v->s = realloc(v->s, (v->c = v->c * 2 + 64) * sizeof(*v->s)))) abort();
    v->s[v->n++] = (struct seg){ at, a, b, w, rgb, soft, false, -1 };
}
static int by_at(const void *a, const void *b) {
    return cmp_float(&((const struct seg *)a)->at, &((const struct seg *)b)->at);
}
static int by_a(const void *a, const void *b) {
    return cmp_float(&((const struct seg *)a)->a, &((const struct seg *)b)->a);
}

static void segs_join(struct segs *v) {
    if (!v->n) return;
    qsort(v->s, v->n, sizeof(*v->s), by_at);
    int o = 0;
    for (int i = 0, j; i < v->n; i = j) {
        for (j = i + 1; j < v->n && v->s[j].at - v->s[j - 1].at <= .8f && v->s[j].at - v->s[i].at <= 1.8f;) j++;
        qsort(v->s + i, j - i, sizeof(*v->s), by_a);
        int from = o;
        for (int k = i; k < j; k++) {
            struct seg s = v->s[k], *l = o > from ? &v->s[o - 1] : NULL;
            if (l && s.a <= l->b + 2.2f) {
                if (l->soft && !s.soft) l->rgb = s.rgb, l->at = s.at, l->soft = false;
                l->b = MAX(l->b, s.b), l->w = MAX(l->w, s.w);
            } else v->s[o++] = s;
        }
    }
    v->n = o;
    o = 0;
    for (int i = 0; i < v->n; i++)  // dots that did not become a line
        if (v->s[i].b - v->s[i].a >= 3.5f) v->s[o++] = v->s[i];
    v->n = o;
}

static int root(int *up, int i) {
    while (up[i] != i) i = up[i] = up[up[i]];
    return i;
}

static int places(const struct segs *v, int comp, float tol, float *o, int most) {  // where the lines of a grid are
    int n = 0;
    float sum = 0, last = -1e9f;
    int k = 0, hard = 0;
    for (int i = 0; i < v->n; i++) {  // they are sorted
        const struct seg *s = &v->s[i];
        if (s->comp != comp) continue;
        if (s->at - last > tol || (n && s->at - o[n - 1] > tol * 1.6f)) {
            if (n == most) return -1;
            o[n++] = s->at, sum = s->at, k = 1, hard = !s->soft;
        } else if (!s->soft && !hard) o[n - 1] = sum = s->at, k = 1, hard = 1;
        else if (s->soft == !hard) sum += s->at, k++, o[n - 1] = sum / k;
        last = s->at;
    }
    return n;
}

static int slot(const float *v, int n, float x) {  // v[i] <= x < v[i + 1]
    if (x < v[0] || x >= v[n]) return -1;
    int a = 0, z = n - 1;
    while (a < z) {
        int m = (a + z + 1) / 2;
        if (v[m] <= x) a = m;
        else z = m - 1;
    }
    return a;
}

static void cover(float *sum, int stride, const float *v, int n, float a, float b) {
    for (int r = 0; r + 1 < n; r++) {
        float o = MIN(b, v[r + 1]) - MAX(a, v[r]);
        if (o > 0) sum[r * stride] += o;
    }
}

static int nearest(const float *v, int n, float x) {
    int k = 0;
    for (int i = 1; i < n; i++)
        if (fabsf(v[i] - x) < fabsf(v[k] - x)) k = i;
    return k;
}

static void use_marks(struct work *w, const float *b, bool boxes) {
    for (int i = 0; i < w->nm; i++) {
        struct mark *m = &w->m[i];
        if (m->kind != MK_LEVEL && m->kind != MK_PLUMB && m->kind != MK_SMALL && !(boxes && m->kind == MK_BOX))
            continue;
        if (m->kind == MK_SMALL && m->round) continue;
        if (m->x0 >= b[0] - 3 && m->x1 <= b[2] + 3 && m->y0 >= b[1] - 3 && m->y1 <= b[3] + 3) m->used = true;
    }
}

enum { MOST_X = 82, MOST_Y = 402 };
static bool figure(struct work *w, const float *b, int own);

// Many tables have only some of their lines. Free room that goes down between the words of a column is a line that
// nobody drew
static int more_columns(struct work *w, float *x, int nx, const float *y, int ny) {
    struct piece **v = mem_get(&w->mem, (w->np + 1) * sizeof(*v));
    for (int c = 0; c + 1 < nx && nx < MOST_X - 2; c++) {
        int n = 0;
        if (x[c + 1] - x[c] < 4 * w->body) continue;
        for (int i = 0; i < w->np && n < 600; i++) {
            struct piece *p = w->p[i];
            float mx = (p->x0 + p->x1) / 2, my = (p->y0 + p->y1) / 2;
            if (!p->gone && !p->turn && !p->slant && mx > x[c] && mx < x[c + 1] && my > y[0] && my < y[ny - 1])
                v[n++] = p;
        }
        if (n < 5) continue;
        int best = 0, lines = 0;
        float at = 0, wide = 0;
        for (int i = 0; i < n; i++) {
            bool first = true;
            for (int k = 0; k < i && first; k++) first = fabsf(v[k]->base - v[i]->base) > .35f * v[i]->size;
            lines += first;
        }
        for (int i = 0; i < n; i++) {
            float z = v[i]->size, a = v[i]->x1, b = 1e9f;
            for (int k = 0; k < n; k++)
                if (k != i && fabsf(v[k]->base - v[i]->base) < .35f * z && v[k]->x0 >= a) b = MIN(b, v[k]->x0);
            if (b > 1e8f || b - a < z) continue;
            int cross = 0, rows = 0;
            for (int k = 0; k < n; k++) {
                if (v[k]->x0 >= b - .5f || v[k]->x1 <= a + .5f) continue;
                if (v[k]->x0 <= a + .5f && b - v[k]->x1 >= z) a = v[k]->x1;
                else if (v[k]->x1 >= b - .5f && v[k]->x0 - a >= z) b = v[k]->x0;
                else cross++;
            }
            for (int k = 0; k < n; k++) {  // lines with words on both sides
                bool left = false, right = false, first = true;
                for (int q = 0; q < n; q++) {
                    if (fabsf(v[q]->base - v[k]->base) > .35f * z) continue;
                    first &= q >= k, left |= v[q]->x1 <= a + .5f, right |= v[q]->x0 >= b - .5f;
                }
                rows += first && left && right;
            }
            if (cross > .25f * rows || rows < best || (rows == best && b - a <= wide)) continue;
            best = rows, at = (a + b) / 2, wide = b - a;
        }
        if (best < MAX(3, .3f * lines)) continue;
        memmove(x + c + 2, x + c + 1, (nx - c - 1) * sizeof(*x));
        x[c + 1] = at, nx++, c--;
    }
    return nx;
}

// the same for rows. made[r]: line r was not in the file
static int more_rows(struct work *w, const float *x, int nx, float *y, int ny, bool *made) {
    struct line_ {
        float base, top, low;
        u64 cols;
    } *b = mem_get(&w->mem, 400 * sizeof(*b));
    int cols = nx - 1;
    memset(made, 0, MOST_Y + 2);
    if (cols < 2 || cols > 60) return ny;
    for (int r = 0; r + 1 < ny && ny < MOST_Y - 2; r++) {
        int nb = 0, starts = 0, col[64][4];  // lines, full ones, numbers, all letters
        u64 used = 0, number = 0;
        if (y[r + 1] - y[r] < 2.4f * w->body) continue;
        memset(col, 0, sizeof(col)), memset(b, 0, 400 * sizeof(*b));
        for (int i = 0; i < w->np; i++) {
            const struct piece *p = w->p[i];
            float mx = (p->x0 + p->x1) / 2, my = (p->y0 + p->y1) / 2;
            if (p->gone || mx < x[0] || mx > x[cols] || my < y[r] || my > y[r + 1]) continue;
            if (p->turn || p->slant) {
                nb = 0;
                break;
            }
            int c = slot(x, cols, mx), k = 0, digits = 0;
            if (c < 0) continue;
            while (k < nb && fabsf(b[k].base - p->base) > .35f * p->size) k++;
            if (k == nb && nb == 400) break;
            if (k == nb) b[nb++] = (struct line_){ p->base, p->y0, p->y1, 0 };
            b[k].cols |= 1ull << c, b[k].top = MIN(b[k].top, p->y0), b[k].low = MAX(b[k].low, p->y1), used |= 1ull << c;
            for (int a = p->a; a < p->a + p->n; a++) digits += w->t->c[a].u >= '0' && w->t->c[a].u <= '9';
            col[c][0]++, col[c][1] += p->x1 > x[c + 1] - MAX(2 * p->size, .12f * (x[c + 1] - x[c])) && p->letters > 8,
                col[c][2] += digits * 2 >= p->letters && p->letters < 24;
        }
        if (nb < 2 || !(used & (used - 1))) continue;
        bool prose = false;
        for (int c = 0; c < cols; c++) {
            if (col[c][0] > 2 && col[c][1] >= .4f * col[c][0]) prose = true;
            if (col[c][0] > 1 && col[c][2] >= .8f * col[c][0]) number |= 1ull << c;
        }
        for (int i = 1; i < nb; i++)  // from top to bottom
            for (int k = i; k > 0 && b[k].base < b[k - 1].base; k--) {
                struct line_ t = b[k];
                b[k] = b[k - 1], b[k - 1] = t;
            }
        bool begins[400] = { 0 };
        for (int i = 0; i < nb; i++) {
            u64 m = b[i].cols;
            begins[i] = i && (number ? (m & number) != 0 && (m & (m - 1)) : (m & (m - 1)) != 0);
            starts += begins[i];
        }
        if (number ? !starts : prose || starts < 2 || starts + 1 < .6f * nb) continue;
        for (int i = 1, at = r + 1; i < nb && ny < MOST_Y - 2; i++) {
            if (!begins[i]) continue;
            float mid = (b[i - 1].low + b[i].top) / 2;
            if (mid <= y[at - 1] + 2 || mid >= y[at] - 2) continue;
            memmove(y + at + 1, y + at, (ny - at) * sizeof(*y)),
                memmove(made + at + 1, made + at, (ny - at) * sizeof(*made));
            y[at] = mid, made[at] = true, at++, ny++, r++;
        }
    }
    return ny;
}

static int by_row(const void *a, const void *b) {
    const struct piece *x = *(struct piece *const *)a, *y = *(struct piece *const *)b;
    return x->row != y->row                        ? x->row - y->row
        : fabsf(x->base - y->base) > .4f * x->size ? cmp_float(&x->base, &y->base)
                                                   : cmp_float(&x->x0, &y->x0);
}

static void grid(struct work *w, struct segs *lv, struct segs *pl, int comp, struct blist *found) {
    float xs[MOST_X + 2], ys[MOST_Y + 2], b[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
    bool hard = false;
    int nx = places(pl, comp, 3, xs + 1, MOST_X - 2), ny = places(lv, comp, 2.6f, ys + 1, MOST_Y - 2);
    double len = 0;
    u32 rgb = 0;
    for (int k = 0; k < 2; k++) {
        const struct segs *v = k ? pl : lv;
        for (int i = 0; i < v->n; i++) {
            const struct seg *s = &v->s[i];
            if (s->comp != comp) continue;
            hard |= !s->soft;
            if (!s->soft && s->b - s->a > len) len = s->b - s->a, rgb = s->rgb;
            if (k) b[0] = MIN(b[0], s->at), b[2] = MAX(b[2], s->at), b[1] = MIN(b[1], s->a), b[3] = MAX(b[3], s->b);
            else b[1] = MIN(b[1], s->at), b[3] = MAX(b[3], s->at), b[0] = MIN(b[0], s->a), b[2] = MAX(b[2], s->b);
        }
    }
    bool slide = w->what & PBW_SLIDE;
    if (slide && (nx < 0 || ny < 0)) return;
    if (nx < 0 || ny < 0) {  // squared paper
        mark_add(w, (struct mark){ .kind = MK_INK, .x0 = b[0], .y0 = b[1], .x1 = b[2], .y1 = b[3] });
        use_marks(w, b, false);
        return;
    }
    // a table may be open at its sides
    float *x = xs + 1, *y = ys + 1;
    if (!nx || !ny) return;
    if (b[0] < x[0] - 6) x--, x[0] = b[0], nx++;
    if (b[2] > x[nx - 1] + 6) x[nx++] = b[2];
    if (b[1] < y[0] - 6) y--, y[0] = b[1], ny++;
    if (b[3] > y[ny - 1] + 6) y[ny++] = b[3];
    if (nx < 2 || ny < 2) return;
    bool made[MOST_Y + 2] = { 0 };
    if (hard && nx + ny > 4 && !(w->what & PBW_SLIDE))
        nx = more_columns(w, x, nx, y, ny), ny = more_rows(w, x, nx, y, ny, made);
    int cols = nx - 1, rows = ny - 1;
    float *vc = mem_get(&w->mem, rows * nx * sizeof(float)), *hc = mem_get(&w->mem, ny * cols * sizeof(float));
    memset(vc, 0, rows * nx * sizeof(float)), memset(hc, 0, ny * cols * sizeof(float));
    for (int i = 0; i < pl->n; i++)
        if (pl->s[i].comp == comp) cover(vc + nearest(x, nx, pl->s[i].at), nx, y, ny, pl->s[i].a, pl->s[i].b);
    for (int i = 0; i < lv->n; i++)
        if (lv->s[i].comp == comp) cover(hc + nearest(y, ny, lv->s[i].at) * cols, 1, x, nx, lv->s[i].a, lv->s[i].b);
    for (int r = 1; r < rows; r++) {
        if (!made[r]) continue;
        int up = r - 1, low = r + 1;
        while (up > 0 && made[up]) up--;
        while (low < rows && made[low]) low++;
        for (int c = 0; c < cols; c++)  // only in cells that end where this row did
            if ((!up || hc[up * cols + c] >= .55f * (x[c + 1] - x[c])) &&
                (low == rows || hc[low * cols + c] >= .55f * (x[c + 1] - x[c])))
                hc[r * cols + c] = x[c + 1] - x[c];
    }
#define WALL(r, c)  (vc[(r) * nx + (c)] >= MIN(.55f * (y[(r) + 1] - y[r]), y[(r) + 1] - y[r] - 1))
#define FLOOR(r, c) (hc[(r) * cols + (c)] >= MIN(.55f * (x[(c) + 1] - x[c]), x[(c) + 1] - x[c] - 1))
    int *own = mem_get(&w->mem, rows * cols * sizeof(int)), nk = 0;
    memset(own, -1, rows * cols * sizeof(int));
    struct tcell *k = mem_get(&w->mem, rows * cols * sizeof(*k));
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            if (own[r * cols + c] >= 0) continue;
            int span = 1, down = 1;
            while (c + span < cols && own[r * cols + c + span] < 0 && !WALL(r, c + span)) span++;
            for (; r + down < rows; down++) {
                bool open = true;
                for (int i = c; i < c + span && open; i++)
                    open = !FLOOR(r + down, i) && own[(r + down) * cols + i] < 0 && (i == c || !WALL(r + down, i));
                if (!open || (c && !WALL(r + down, c) && WALL(r, c)) || (c + span < cols && !WALL(r + down, c + span)))
                    break;
            }
            for (int i = r; i < r + down; i++)
                for (int j = c; j < c + span; j++) own[i * cols + j] = nk;
            k[nk++] = (struct tcell){ .r = r, .c = c, .span = span, .down = down };
        }
    // rows without lines between their cells: the words show where they end
    for (int i = 0; i < nk; i++)
        for (int c = k[i].c + 1; c < k[i].c + k[i].span; c++) {
            bool left = false, right = false, over = false;
            for (int q = 0; q < w->np && !over; q++) {
                const struct piece *p = w->p[q];
                float mid = (p->y0 + p->y1) / 2;
                if (p->gone || mid < y[k[i].r] || mid > y[k[i].r + k[i].down] || p->x1 < x[k[i].c] ||
                    p->x0 > x[k[i].c + k[i].span])
                    continue;
                if (p->x1 <= x[c] + 1) left = true;
                else if (p->x0 >= x[c] - 1) right = true;
                else over = true;
            }
            if (over || !left || !right) continue;
            k[nk] = k[i], k[nk].c = c, k[nk].span = k[i].c + k[i].span - c, k[i].span = c - k[i].c;
            for (int r = k[i].r; r < k[i].r + k[i].down; r++)
                for (int q = c; q < c + k[nk].span; q++) own[r * cols + q] = nk;
            nk++;
        }
    // what is in the cells
    int all = 0, ntext = 0, most = 0, ink = 0, page = 0;
    float B[4] = { x[0], y[0], x[cols], y[rows] };
    for (int i = 0; i < w->np; i++) {
        struct piece *p = w->p[i];
        if (p->gone) continue;
        page += p->letters;
        if (p->x1 < B[0] || p->x0 > B[2] || p->y1 < B[1] || p->y0 > B[3]) continue;
        const struct pch *c = w->t->c;
        for (int a = p->a; a < p->a + p->n; a++) {
            if (c[a].u == ' ') continue;
            int q = p->turn & 3;
            float cx = c[a].x +
                (q == 0 ? c[a].w / 2
                        : q == 1 ? c[a].size * .3f
                                 : -c[a].size * .3f),
                  cy = c[a].y -
                (q == 0 ? c[a].size * .3f
                        : q == 1 ? -c[a].w / 2
                                 : c[a].w / 2);
            int sc = slot(x, cols, cx), sr = slot(y, rows, cy);
            if (sc >= 0 && sr >= 0) k[own[sr * cols + sc]].letters++, all++;
        }
    }
    for (int i = 0; i < nk; i++) ntext += k[i].letters > 0, most = MAX(most, k[i].letters);
    for (int i = 0; i < w->nm; i++)
        if (w->m[i].kind == MK_INK && w->m[i].x0 < B[2] - 2 && w->m[i].x1 > B[0] + 2 && w->m[i].y0 < B[3] - 2 &&
            w->m[i].y1 > B[1] + 2)
            ink++;
    if (nk == 1 && slide) return;
    if (nk == 1) {  // a frame
        if (!hard || (!(w->what & PBW_SLIDE) && figure(w, B, -1))) return;
        bool joined = false;  // a line or an arrow leads to it
        for (int i = 0, n = w->nm; i < n && all; i++) {
            struct mark *m = &w->m[i];
            if (m->used || m->x0 > B[2] + 8 || m->x1 < B[0] - 8 || m->y0 > B[3] + 8 || m->y1 < B[1] - 8 ||
                (m->x0 <= B[0] && m->x1 >= B[2] && m->y0 <= B[1] && m->y1 >= B[3]))
                continue;
            bool side = m->kind == MK_LEVEL && m->y0 > B[1] + 2 && m->y0 < B[3] - 2 && m->x1 - m->x0 > 8 &&
                (fabsf(m->x0 - B[2]) < 8 || fabsf(m->x1 - B[0]) < 8);
            side |= m->kind == MK_PLUMB && m->x0 > B[0] + 2 && m->x0 < B[2] - 2 && m->y1 - m->y0 > 8 &&
                (fabsf(m->y0 - B[3]) < 8 || fabsf(m->y1 - B[1]) < 8);
            if (side) m->kind = MK_INK;
            joined |= side ||
                (m->kind == MK_INK && (m->x0 > B[2] - 4 || m->x1 < B[0] + 4 || m->y0 > B[3] - 4 || m->y1 < B[1] + 4));
        }
        if (joined && !(w->what & PBW_SLIDE)) {
            use_marks(w, B, false);
            mark_add(w, (struct mark){ .kind = MK_INK, .x0 = B[0], .y0 = B[1], .x1 = B[2], .y1 = B[3], .at = -1 });
            return;
        }
        if (all >= 12 && !ink && B[2] - B[0] > 60 && B[3] - B[1] > 1.7f * w->body &&
            (B[2] - B[0]) * (B[3] - B[1]) < .5f * w->w * w->h && all < MAX(.6f * page, 300) && !(w->what & PBW_SLIDE)) {
            // words in a box
        } else if (all) {
            for (int i = 0; i < w->nm; i++)
                if ((w->m[i].kind == MK_LEVEL || w->m[i].kind == MK_PLUMB) && w->m[i].x0 >= B[0] - 3 &&
                    w->m[i].x1 <= B[2] + 3 && w->m[i].y0 >= B[1] - 3 && w->m[i].y1 <= B[3] + 3 &&
                    ((w->m[i].kind == MK_LEVEL && (fabsf(w->m[i].y0 - B[1]) < 3 || fabsf(w->m[i].y0 - B[3]) < 3)) ||
                        (w->m[i].kind == MK_PLUMB && (fabsf(w->m[i].x0 - B[0]) < 3 || fabsf(w->m[i].x0 - B[2]) < 3))))
                    w->m[i].frame = true;
            return;
        } else {
            if ((B[2] - B[0]) * (B[3] - B[1]) < w->w * w->h * .8f && B[2] - B[0] > 17)
                mark_add(w, (struct mark){ .kind = MK_INK, .x0 = B[0], .y0 = B[1], .x1 = B[2], .y1 = B[3] });
            return;
        }
    }
    bool head = true, side = true;  // the first row or column is written
    for (int c = 0; c < cols; c++) head &= k[own[c]].letters > 0;
    for (int r = 0; r < rows; r++) side &= k[own[r * cols]].letters > 0;
    bool good = nk == 1 ||
        (hard ? ntext >= 2 && (ntext >= nk * .25f || (!ink && ntext >= nk * .12f) || (!ink && (head || side)))
              : cols > 1 && rows > 1 && ntext >= 2 && ntext >= nk * .5f && all / ntext <= 200);
    if (nk > 1 && most > 1500 && most > page * .6f) good = false;  // the frame of the page
    if (ink > 3 && ntext < nk * .5f && nk > 6) good = false;
    if (slide && good) {  // a chart: hardly anything in it, or the words are next to the lines
        int full = 0;
        for (int r = 0; r < rows; r++) {
            int in = 0;
            for (int i = 0; i < nk; i++) in += k[i].r <= r && k[i].r + k[i].down > r && k[i].letters;
            full += in > 1 || cols == 1;
        }
        good = full * 2 > rows && ntext * 3 > nk;
        for (int i = 0; i < nk && nk > 8; i++)  // one cell takes nearly everything: the frame of a drawing
            if ((x[k[i].c + k[i].span] - x[k[i].c]) * (y[k[i].r + k[i].down] - y[k[i].r]) >
                .4f * (B[2] - B[0]) * (B[3] - B[1]))
                good = false;
        // words far from each other in one cell: these are no cells
        struct piece **v = mem_get(&w->mem, (w->np + 1) * sizeof(*v));
        int n = 0, odd = 0;
        for (int i = 0; i < w->np && good; i++) {
            struct piece *p = w->p[i];
            if (p->gone || p->turn || p->slant) continue;
            int sc = slot(x, cols, (p->x0 + p->x1) / 2), sr = slot(y, rows, (p->y0 + p->y1) / 2);
            if (sc >= 0 && sr >= 0) p->row = own[sr * cols + sc], v[n++] = p;
        }
        qsort(v, n, sizeof(*v), by_row);
        for (int i = 1; i < n; i++) {
            const struct piece *p = v[i - 1], *q = v[i];
            if (p->row != q->row) continue;
            float z = MIN(p->size, q->size), d = q->base - p->base;
            odd += d < .45f * z ? q->x0 - p->x1 > 2.5f * z : d > 2.7f * MAX(p->size, q->size);
        }
        if (odd > 1) good = false;
    }
    if (!good) {
        if (!hard || slide) return;
        if (all < 300 && (nk > 1 || ink))
            mark_add(w, (struct mark){ .kind = MK_INK, .x0 = B[0], .y0 = B[1], .x1 = B[2], .y1 = B[3] }),
                use_marks(w, B, false);
        else
            for (int i = 0; i < w->nm; i++)
                if (w->m[i].x0 >= B[0] - 3 && w->m[i].x1 <= B[2] + 3 && w->m[i].y0 >= B[1] - 3 &&
                    w->m[i].y1 <= B[3] + 3 && w->m[i].kind <= MK_PLUMB)
                    w->m[i].frame = true;
        return;
    }
    for (int i = 0; i < nk; i++) k[i].letters = 0;
    for (int i = 0, np = w->np; i < np; i++) {  // the letters go into the cells; pieces that lie in several are cut
        struct piece *p = w->p[i];
        if (p->gone || p->x1 < B[0] || p->x0 > B[2] || p->y1 < B[1] || p->y0 > B[3]) continue;
        if (p->turn || p->slant) {
            int sc = slot(x, cols, (p->x0 + p->x1) / 2), sr = slot(y, rows, (p->y0 + p->y1) / 2);
            if (sc >= 0 && sr >= 0) cell_piece(&k[own[sr * cols + sc]], p);
            continue;
        }
        for (struct piece *q = p, *more; q; q = more) {
            int cell = -2, a = q->a;
            more = NULL;
            for (; a < q->a + q->n; a++) {
                const struct pch *c = &w->t->c[a];
                if (c->u == ' ') continue;
                int sc = slot(x, cols, c->x + c->w / 2), sr = slot(y, rows, c->y - c->size * .3f),
                    in = sc >= 0 && sr >= 0 ? own[sr * cols + sc] : -1;
                if (cell == -2) cell = in;
                else if (in != cell) break;
            }
            if (a < q->a + q->n) more = cut_piece(w, q, a);
            if (cell >= 0 && !q->gone) cell_piece(&k[cell], q);
            if (more && more->gone) more = NULL;
        }
    }
    for (int i = 0; i < nk; i++)
        k[i].shade = shade_at(w, x[k[i].c], y[k[i].r], x[k[i].c + k[i].span], y[k[i].r + k[i].down]);
    use_marks(w, B, true);
    block_add(found, table_of(w, k, nk, x, cols, y, rows, hard, true, rgb));
#undef WALL
#undef FLOOR
}

struct extent {
    int comp;
    float x0, y0, x1, y1;
};
static int by_extent(const void *a, const void *b) {
    const struct extent *x = a, *y = b;
    float p = (x->x1 - x->x0) * (x->y1 - x->y0), q = (y->x1 - y->x0) * (y->y1 - y->y0);
    return p > q ? -1 : p < q;
}

// charts and drawings on a panel of their own, white or with a frame: what is in it stays together, with its words
static bool figure(struct work *w, const float *b, int own) {  // own: the shape that is the panel itself, or -1
    float lx = b[2] - b[0], ly = b[3] - b[1];
    int inks = 0, lines = 0, letters = 0, prose = 0;
    if (lx < 60 || ly < 40 || lx * ly > .8f * w->w * w->h) return false;
    for (int k = 0; k < w->nm; k++) {
        const struct mark *q = &w->m[k];
        if (q->used || (own >= 0 && q->at == own) || q->x0 < b[0] - 1 || q->x1 > b[2] + 1 || q->y0 < b[1] - 1 ||
            q->y1 > b[3] + 1)
            continue;
        if (q->kind <= MK_PLUMB) {
            bool lv = q->kind == MK_LEVEL;
            float len = lv ? q->x1 - q->x0 : q->y1 - q->y0;
            if (lv ? MIN(fabsf(q->y0 - b[1]), fabsf(q->y0 - b[3])) < 2
                   : MIN(fabsf(q->x0 - b[0]), fabsf(q->x0 - b[2])) < 2)
                continue;                                   // the frame
            if (len > .97f * (lv ? lx : ly)) return false;  // a table
            lines++;
        } else if (q->kind == MK_INK || q->kind == MK_PIC ||
            (q->kind == MK_BOX && !white(q->rgb) && (q->x1 - q->x0) * (q->y1 - q->y0) < .9f * lx * ly)) {
            bool words = false;
            for (int t = 0; t < w->np && !words && q->kind == MK_BOX; t++) {
                const struct piece *p = w->p[t];
                float x = (p->x0 + p->x1) / 2, y = (p->y0 + p->y1) / 2;
                words = !p->gone && x > q->x0 && x < q->x1 && y > q->y0 && y < q->y1;
            }
            inks += !words;
        }
    }
    if (!(inks > 2 || (inks && lines > 2))) return false;
    for (int t = 0; t < w->np; t++) {
        const struct piece *p = w->p[t];
        float x = (p->x0 + p->x1) / 2, y = (p->y0 + p->y1) / 2;
        if (p->gone || x < b[0] || x > b[2] || y < b[1] || y > b[3]) continue;
        letters += p->letters, prose += p->letters > 34 ? p->letters : 0;
    }
    if (letters > 700 || prose > 150) return false;
    use_marks(w, b, true);
    mark_add(w, (struct mark){ .kind = MK_INK, .x0 = b[0], .y0 = b[1], .x1 = b[2], .y1 = b[3], .at = -1 });
    if (!(w->fig = realloc(w->fig, (w->nfig + 1) * sizeof(*w->fig)))) abort();
    memcpy(w->fig[w->nfig++], b, sizeof(*w->fig));
    return true;
}

static void figures(struct work *w) {
    int n = w->nm;
    for (int i = 0; i < n; i++) {
        const struct mark *m = &w->m[i];
        float b[4] = { m->x0, m->y0, m->x1, m->y1 };
        if (m->used) continue;
        if (m->kind == MK_LEVEL) {  // the first line of a frame
            int lv = 0, pl = 0;
            for (int k = i; k < n && w->m[k].at == m->at; k++) {
                const struct mark *q = &w->m[k];
                if (q->kind > MK_PLUMB) continue;
                lv += q->kind == MK_LEVEL, pl += q->kind == MK_PLUMB;
                b[0] = MIN(b[0], q->x0), b[1] = MIN(b[1], q->y0), b[2] = MAX(b[2], q->x1), b[3] = MAX(b[3], q->y1);
            }
            if (lv != 2 || pl != 2 || (i && w->m[i - 1].at == m->at)) continue;
        } else if (m->kind != MK_BOX || !white(m->rgb)) continue;
        figure(w, b, m->at);
    }
}

static void grids(struct work *w, struct blist *found) {
    struct segs lv = { 0 }, pl = { 0 };
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if (m->used) continue;
        if (m->kind == MK_LEVEL) seg_add(&lv, m->y0, m->x0, m->x1, m->w, m->rgb, false);
        else if (m->kind == MK_PLUMB) seg_add(&pl, m->x0, m->y0, m->y1, m->w, m->rgb, false);
        else if (m->kind == MK_BOX && !white(m->rgb) && (m->x1 - m->x0 < w->w * .96f || m->y1 - m->y0 < w->h * .9f)) {
            seg_add(&lv, m->y0, m->x0, m->x1, 0, m->rgb, true), seg_add(&lv, m->y1, m->x0, m->x1, 0, m->rgb, true);
            seg_add(&pl, m->x0, m->y0, m->y1, 0, m->rgb, true), seg_add(&pl, m->x1, m->y0, m->y1, 0, m->rgb, true);
        }
    }
    segs_join(&lv), segs_join(&pl);
    lv.n = MIN(lv.n, 4000), pl.n = MIN(pl.n, 4000);
    int n = lv.n + pl.n, *up = malloc((n + 1) * sizeof(int)), ne = 0;
    struct extent *e = malloc((n + 1) * sizeof(*e));
    if (!up || !e) abort();
    for (int i = 0; i < n; i++) up[i] = i;
    for (int i = 0; i < lv.n; i++)
        for (int j = 0; j < pl.n; j++) {
            const struct seg *h = &lv.s[i], *v = &pl.s[j];
            if (v->at < h->a - 3 || v->at > h->b + 3 || h->at < v->a - 3 || h->at > v->b + 3) continue;
            int a = root(up, i), b = root(up, lv.n + j);
            if (a != b) up[a] = b;
        }
    for (int i = 0; i < n; i++) {
        struct seg *s = i < lv.n ? &lv.s[i] : &pl.s[i - lv.n];
        s->comp = root(up, i);
        struct extent q = i < lv.n ? (struct extent){ s->comp, s->a, s->at, s->b, s->at }
                                   : (struct extent){ s->comp, s->at, s->a, s->at, s->b };
        int k = ne - 1;
        while (k >= 0 && e[k].comp != s->comp) k--;
        if (k < 0) e[ne++] = q;
        else
            e[k].x0 = MIN(e[k].x0, q.x0), e[k].y0 = MIN(e[k].y0, q.y0), e[k].x1 = MAX(e[k].x1, q.x1),
            e[k].y1 = MAX(e[k].y1, q.y1);
    }
    qsort(e, ne, sizeof(*e), by_extent);
    for (int i = 0; i < ne; i++) {
        bool inside = false;
        for (int k = 0; k < found->n && !inside; k++)
            inside = e[i].x0 >= found->b[k].x0 - 3 && e[i].x1 <= found->b[k].x1 + 3 && e[i].y0 >= found->b[k].y0 - 3 &&
                e[i].y1 <= found->b[k].y1 + 3;
        for (int k = 0; k < w->nfig && !inside; k++)
            inside = e[i].x0 >= w->fig[k][0] - 3 && e[i].x1 <= w->fig[k][2] + 3 && e[i].y0 >= w->fig[k][1] - 3 &&
                e[i].y1 <= w->fig[k][3] + 3;
        if (!inside) grid(w, &lv, &pl, e[i].comp, found);
    }
    free(up), free(e), free(lv.s), free(pl.s);
}

// ---- columns
// ------------------------------------------------------------------------------------------------------------
struct trow {  // pieces with the same base line
    float base, size, y0, y1;
    int n, cells;
};
struct column {
    float x0, x1;
    int n, letters, digits;
    float fill;
};

static int by_base(const void *a, const void *b) {
    const struct item *x = *(struct item *const *)a, *y = *(struct item *const *)b;
    float p = x->p ? x->p->base : x->y1, q = y->p ? y->p->base : y->y1;
    return p < q ? -1 : p > q ? 1 : cmp_float(&x->x0, &y->x0);
}

static int rows_in(struct work *w, struct item **it, int n, struct trow **o) {  // text only, sorted by base line
    struct trow *r = mem_get(&w->mem, (n + 1) * sizeof(*r));
    int k = 0;
    for (int i = 0; i < n; i++) {
        struct piece *p = it[i]->p;
        if (!p) continue;
        if (!k || p->base - r[k - 1].base > .42f * MIN(p->size, r[k - 1].size))
            r[k++] = (struct trow){ p->base, p->size, p->y0, p->y1, 0, 0 };
        struct trow *q = &r[k - 1];
        q->n++, q->y0 = MIN(q->y0, p->y0), q->y1 = MAX(q->y1, p->y1), q->size = MAX(q->size, p->size);
        p->row = k - 1;
    }
    *o = r;
    return k;
}

// columns: where hardly any piece lies across. tol: so many rows may do it
static int columns_in(struct work *w, struct item **it, int n, float least, int tol, struct column *c, int most) {
    struct {
        float x;
        int by;
    } *e = mem_get(&w->mem, (2 * n + 1) * sizeof(*e)), t;
    int ne = 0, k = 0, in = 0;
    for (int i = 0; i < n; i++) e[ne].x = it[i]->x0, e[ne++].by = 1, e[ne].x = it[i]->x1, e[ne++].by = -1;
    for (int g = ne / 2; g > 0; g /= 2)  // sorted, ends first
        for (int i = g; i < ne; i++) {
            t = e[i];
            int j = i;
            for (; j >= g && (e[j - g].x > t.x || (e[j - g].x == t.x && e[j - g].by > t.by)); j -= g) e[j] = e[j - g];
            e[j] = t;
        }
    for (int i = 0; i < ne; i++) {
        int was = in;
        in += e[i].by;
        if (was <= tol && in > tol) {
            if (k && e[i].x - c[k - 1].x1 < least) continue;
            if (k == most) return k;
            c[k++] = (struct column){ .x0 = e[i].x, .x1 = e[i].x };
        } else if (was > tol && in <= tol) c[k - 1].x1 = e[i].x;
    }
    return k;
}

struct gap {
    float a, b, top, bot;
    int rows;
};

static int side_rows(const struct work *w, struct item **it, int n, const struct gap *g, bool right) {
    int k = 0;
    float last = -1e9f;
    for (int i = 0; i < n; i++) {
        float mid = (it[i]->y0 + it[i]->y1) / 2;
        if (mid < g->top || mid > g->bot || (right ? it[i]->x0 < g->b - .5f : it[i]->x1 > g->a + .5f)) continue;
        if (it[i]->b) {
            k += CLAMP((int)((it[i]->y1 - it[i]->y0) / (1.3f * w->body)), 0, 50);
            continue;
        }
        if (it[i]->p->base - last > .5f * it[i]->p->size) k++, last = it[i]->p->base;
    }
    return k;
}

static bool in_line(struct item **it, int n,
    const struct gap *g) {  // the pieces beside the gap stand below each other, this is no accident
    float v[3][64];
    int k = 0;
    for (int i = 0; i < n && k < 64; i++) {
        float mid = (it[i]->y0 + it[i]->y1) / 2;
        if (mid < g->top || mid > g->bot || it[i]->x0 < g->b - .5f) continue;
        bool first = true;  // of its row, right of the gap
        for (int j = 0; j < n && first; j++)
            first = j == i || it[j]->x0 < g->b - .5f || it[j]->x0 >= it[i]->x0 ||
                MIN(it[j]->y1, it[i]->y1) - MAX(it[j]->y0, it[i]->y0) < 2;
        if (first) v[0][k] = it[i]->x0, v[1][k] = it[i]->x1, v[2][k++] = (it[i]->x0 + it[i]->x1) / 2;
    }
    for (int m = 0; m < 3 && k > 1; m++) {
        float s[64];
        memcpy(s, v[m], k * sizeof(float));
        if (agree(v[m], k, middle(s, k)) >= (k < 4 ? .95f : .6f)) return true;
    }
    return false;
}

static bool best_gap(struct work *w, struct item **it, int n, struct gap *best) {
    float least = MAX(4.5f, w->body * .75f);
    best->rows = 0;
    for (int i = 0; i < n; i++) {
        int j = -1;
        for (int k = 0; k < n; k++) {
            if (k == i || it[k]->x0 < it[i]->x1 - 1 || (j >= 0 && it[k]->x0 >= it[j]->x0)) continue;
            float o = MIN(it[k]->y1, it[i]->y1) - MAX(it[k]->y0, it[i]->y0);
            if (o >= .4f * MIN(it[k]->y1 - it[k]->y0, it[i]->y1 - it[i]->y0)) j = k;
        }
        if (j < 0 || it[j]->x0 - it[i]->x1 < least) continue;
        if (best->rows && it[i]->x1 <= best->a + .5f && it[j]->x0 >= best->b - .5f && it[i]->y0 >= best->top &&
            it[i]->y1 <= best->bot && it[i]->x1 > best->a - 1)
            continue;  // known
        struct gap g = { it[i]->x1, it[j]->x0, -1e9f, 1e9f, 0 };
        float ya = MAX(it[i]->y0, it[j]->y0), yb = MIN(it[i]->y1, it[j]->y1);
        for (int way = 0; way < 2; way++) {
            for (int s = 1; s < n; s++) {
                int k = way ? i + s : i - s;
                if (k < 0 || k >= n) break;
                const struct item *q = it[k];
                if (way ? q->y0 > g.bot : q->y1 < g.top) continue;
                if (q->x0 >= g.b - .5f || q->x1 <= g.a + .5f || (q->y1 > ya && q->y0 < yb)) continue;
                bool up = q->y1 <= ya + 1;
                float a = g.a, b = g.b;
                if (q->x0 <= g.a + .5f && q->x1 < g.b) a = q->x1;
                else if (q->x1 >= g.b - .5f && q->x0 > g.a) b = q->x0;
                else if (q->x0 > g.a && q->x1 < g.b) q->x0 - g.a > g.b - q->x1 ? (b = q->x0) : (a = q->x1);
                else a = b;
                if (b - a >= least) g.a = a, g.b = b;
                else if (up) g.top = MAX(g.top, q->y1);
                else g.bot = MIN(g.bot, q->y0);
            }
        }
        int l = side_rows(w, it, n, &g, false), r = side_rows(w, it, n, &g, true);
        g.rows = MIN(l, r);
        if (g.rows < 2 || (g.rows == 2 && g.b - g.a < 1.2f * w->body)) continue;
        if (g.rows > best->rows || (g.rows == best->rows && g.b - g.a > best->b - best->a)) {
            if (g.rows < 8 && !in_line(it, n, &g)) continue;
            *best = g;
        }
    }
    return best->rows > 0;
}

// ---- tables without lines
// ---------------------------------------------------------------------------------------------------
static void count_columns(struct work *w, struct item **it, int n, struct column *c, int nc) {
    for (int i = 0; i < n; i++) {
        const struct piece *p = it[i]->p;
        if (!p) continue;
        for (int k = 0; k < nc; k++)
            if ((p->x0 + p->x1) / 2 >= c[k].x0 - .5f && (p->x0 + p->x1) / 2 <= c[k].x1 + .5f) {
                c[k].n++, c[k].letters += p->letters, c[k].fill += (p->x1 - p->x0) / MAX(c[k].x1 - c[k].x0, 1);
                for (int a = p->a; a < p->a + p->n; a++) c[k].digits += w->t->c[a].u >= '0' && w->t->c[a].u <= '9';
                break;
            }
    }
}

static bool prose(const struct column *c) {  // running text
    float letters = c->n ? (float)c->letters / c->n : 0, fill = c->n ? c->fill / c->n : 0;
    return c->n >= 3 && c->digits < c->letters / 3 &&
        ((letters >= 25 && fill >= .6f) || (c->n >= 5 && letters >= 15 && fill >= .74f));
}

enum { AS_TABLE, AS_COLUMNS, AS_LINES };
static int judge(struct work *w, struct item **it, int n, struct column *c, int nc, int rows, int rules_) {
    int run = 0, both = 0, blocks = 0;
    for (int k = 0; k < nc; k++) run += prose(&c[k]);
    for (int i = 0; i < n; i++) blocks += it[i]->b != NULL;
    if (blocks || nc < 2 || run >= MAX(2, nc)) return AS_COLUMNS;
    u32 *seen = mem_get(&w->mem, (rows + 1) * sizeof(u32));
    memset(seen, 0, (rows + 1) * sizeof(u32));
    int *own = mem_get(&w->mem, (nc + 1) * sizeof(int));
    memset(own, 0, (nc + 1) * sizeof(int));
    for (int i = 0; i < n; i++)
        for (int k = 0; k < nc; k++)
            if ((it[i]->x0 + it[i]->x1) / 2 >= c[k].x0 - .5f && (it[i]->x0 + it[i]->x1) / 2 <= c[k].x1 + .5f) {
                if (!(seen[it[i]->p->row] >> MIN(k, 31) & 1)) own[k]++;
                seen[it[i]->p->row] |= 1u << MIN(k, 31);
                break;
            }
    for (int r = 0; r < rows; r++) both += (seen[r] & (seen[r] - 1)) != 0;
    int few = rows;
    for (int k = 0; k < nc; k++)
        if (own[k]) few = MIN(few, own[k]);
    if (run >= 2 && nc == run + 1 && nc == 3 && both < rows * .5f) return AS_COLUMNS;
    if (both < few * .55f) return AS_COLUMNS;  // they have nothing to do with each other
    if (run && nc == 2 && both < few * .8f) return AS_COLUMNS;
    if (nc == 2 && rules_ < 3 &&
        rows > 7) {  // the lines of two texts are rarely at the same height, those of a table are
        float *lo = mem_get(&w->mem, rows * 3 * sizeof(float)), *hi = lo + rows, *z = hi + rows;
        int even = 0, off = 0;
        for (int r = 0; r < rows; r++) lo[r] = 1e9f, hi[r] = -1e9f, z[r] = 1e9f;
        for (int i = 0; i < n; i++) {
            const struct piece *p = it[i]->p;
            lo[p->row] = MIN(lo[p->row], p->base), hi[p->row] = MAX(hi[p->row], p->base),
            z[p->row] = MIN(z[p->row], p->size);
        }
        for (int r = 0; r < rows; r++)
            if (seen[r] & (seen[r] - 1)) hi[r] - lo[r] < .04f * z[r] + .1f ? even++ : off++;
        if (off > 3 && off > even) return AS_COLUMNS;
    }
    if (nc == 2 && c[1].digits == c[1].letters && c[1].letters <= c[1].n * 4 && c[0].letters > c[0].n * 5 &&
        c[0].n >= 3) {  // a table of contents
        int last = 0, ok = 0, all = 0;
        for (int i = 0; i < n; i++) {
            const struct piece *p = it[i]->p;
            if ((p->x0 + p->x1) / 2 < c[1].x0) continue;
            int v = 0;
            for (int a = p->a; a < p->a + p->n; a++) v = MIN(v, 100000) * 10 + (int)w->t->c[a].u - '0';
            all++, ok += v >= last, last = v;
        }
        if (all >= 3 && ok == all && last > 1) return AS_LINES;
    }
    return AS_TABLE;
}

static int columns_of(
    struct work *w, struct item **it, int n, const struct trow *r, int a, int b) {  // of the rows a..b-1
    struct item **v = mem_get(&w->mem, (n + 1) * sizeof(*v));
    struct column c[64];
    int m = 0;
    for (int i = 0; i < n; i++)
        if (it[i]->p->row >= a && it[i]->p->row < b && r[it[i]->p->row].n > 1) v[m++] = it[i];
    return m < 4 ? 0 : columns_in(w, v, m, 3, 0, c, 64);
}

// titles above a table and notes below it are not part of it: rows that stand away from the others and do not fit their
// columns. sorts the pieces; from..to-1 are the ones of the table
static bool core(struct work *w, struct item **it, int n, struct item **up, int nup, const float *rule, int nrule,
    int *from, int *to) {
    struct trow *r;
    qsort(it, n, sizeof(*it), by_base);
    int nr = rows_in(w, it, n, &r), a = 0, b = nr, ns = 0;
    if (nr < 3) return false;
    // lines of text that go on from above, words that stick out to the left, titles above the first rule and notes
    // below the last one
    float x0 = 1e9f;
    for (int i = 0; i < n; i++)
        if (r[it[i]->p->row].n > 1) x0 = MIN(x0, it[i]->x0);
    for (int i = 0; i + 2 < nr && r[i].n == 1; i++) {
        const struct piece *p = it[i]->p;
        bool cut = p->x0 < x0 - p->size;
        for (int k = 0; k < nup && !cut; k++) {
            const struct piece *q = up[k]->p;
            cut = q && !q->turn && p->base - q->base > .8f * p->size && p->base - q->base < 1.75f * p->size &&
                fabsf(p->size - q->size) < .08f * p->size && fabsf(p->x0 - q->x0) < 2 &&
                q->x1 - q->x0 > 1.3f * (p->x1 - p->x0);
        }
        for (int k = 0; k < nrule && !cut; k++)
            cut = rule[k] > r[i].base - 1 && rule[k] < r[i + 1].base - .5f * r[i + 1].size &&
                (!k || rule[k - 1] < r[0].y0 - 14);
        if (cut) a = i + 1;
    }
    for (int i = nr - 1; i > a + 1 && r[i].n == 1; i--) {
        const struct piece *p = it[n - (nr - i)]->p;
        bool cut = p->x0 < x0 - p->size;
        for (int k = 0; k < nrule && !cut; k++)
            cut = rule[k] < r[i].base - .5f * r[i].size && rule[k] > r[i - 1].base - 1 && k + 1 == nrule && nrule > 1;
        if (cut) b = i;
    }
    float *s = mem_get(&w->mem, nr * sizeof(float));
    for (int i = 1; i < nr; i++)
        if (r[i].n > 1 && r[i - 1].n > 1) s[ns++] = r[i].base - r[i - 1].base;
    qsort(s, ns, sizeof(*s), cmp_float);
    float far = ns > 1 ? s[ns * 3 / 4] * 1.3f : 0;
    int most = columns_of(w, it, n, r, a, b);
    for (int way = 0; way < 2 && ns > 1 && b - a > 3; way++) {  // alone in their rows, then with others
        if (way) {
            int top = a, low = b;
            for (int i = a + 1; i <= nr / 2 && i + 3 <= b; i++) {
                int k = r[i].base - r[i - 1].base > far ? columns_of(w, it, n, r, i, b) : 0;
                if (k > most) most = k, top = i;
            }
            a = top;
            for (int i = b - 1; i > nr / 2 && i >= a + 3; i--) {
                int k = r[i].base - r[i - 1].base > far ? columns_of(w, it, n, r, a, i) : 0;
                if (k > most) most = k, low = i;
            }
            b = low;
        }
        int top = a, low = b;
        for (int i = a + 1; i + 2 < b && r[i - 1].n == 1; i++)
            if (r[i].base - r[i - 1].base > far || r[i - 1].size > 1.12f * r[i].size) top = i;
        for (int i = b - 1; i > top + 1 && r[i].n == 1; i--)
            if (r[i].base - r[i - 1].base > far) low = i;
        a = top, b = low;
    }
    *from = 0, *to = n;
    while (*from < n && it[*from]->p->row < a) ++*from;
    while (*to > *from && it[*to - 1]->p->row >= b) --*to;
    return (*from > 0 || *to < n) && *to - *from >= 4;
}

// where the cells of a table without lines end: at the edges of colours below them, otherwise near the words
static void borders(struct work *w, struct item **it, int n, const struct column *c, int nc, float x0, float x1,
    float y0, float y1, float *xs) {
    float *v = mem_get(&w->mem, (n + 1) * 4 * sizeof(float)), *q = v + n + 1, *z = q + n + 1, *s = z + n + 1, mid[66];
    int how[66];
    for (int k = 0; k < nc; k++) {
        int m = 0;
        for (int i = 0; i < n; i++)
            if (it[i]->x0 > c[k].x0 - 1 && it[i]->x1 < c[k].x1 + 1)
                v[m] = it[i]->x0, q[m] = it[i]->x1, z[m] = (it[i]->x0 + it[i]->x1) / 2, m++;
        how[k] = PB_LEFT, mid[k] = (c[k].x0 + c[k].x1) / 2;
        if (m < 2) continue;
        memcpy(s, v, m * sizeof(*s));
        float fl = agree(v, m, middle(s, m));
        memcpy(s, q, m * sizeof(*s));
        float fr = agree(q, m, middle(s, m));
        memcpy(s, z, m * sizeof(*s));
        float at = middle(s, m), fc = agree(z, m, at);
        if (fc >= .7f && fc > fl && fc > fr) how[k] = PB_CENTER, mid[k] = at;
        else if (fr > fl && fr >= .6f) how[k] = PB_RIGHT;
    }
    xs[0] = x0 - 5, xs[nc] = x1 + 5;
    bool known[66] = { 0 };
    for (int i = 0; i < w->nm; i++) {
        const struct mark *b = &w->m[i];
        bool box = b->kind == MK_BOX && b->x1 - b->x0 > 8 && b->y1 - b->y0 > 5,
             rule = b->kind == MK_LEVEL && b->x1 - b->x0 > .8f * (x1 - x0);
        if ((!box && !rule) || b->y1 < y0 - 8 || b->y0 > y1 + 8 || b->y1 - b->y0 > (y1 - y0) * 1.5f + 30 ||
            b->x0 < x0 - 30 || b->x1 > x1 + 30)
            continue;
        if (b->x0 < x0 + 1 && (!known[0] || b->x0 < xs[0])) xs[0] = b->x0, known[0] = true;
        if (b->x1 > x1 - 1 && (!known[nc] || b->x1 > xs[nc])) xs[nc] = b->x1, known[nc] = true;
        for (int k = 1; k < nc && box; k++) {
            if (b->x0 > c[k - 1].x1 - .5f && b->x0 < c[k].x0 + .5f) xs[k] = b->x0, known[k] = true;
            if (b->x1 > c[k - 1].x1 - .5f && b->x1 < c[k].x0 + .5f) xs[k] = b->x1, known[k] = true;
        }
    }
    for (int k = nc - 1; k > 0; k--) {
        if (known[k]) continue;
        float a = c[k - 1].x1, b = c[k].x0, near = MIN((b - a) / 2, 5);
        if (how[k - 1] == PB_RIGHT) xs[k] = how[k] == PB_LEFT ? (a + b) / 2 : a + near;
        else if (how[k] == PB_CENTER)
            xs[k] = clampf(how[k - 1] == PB_CENTER ? (mid[k - 1] + mid[k]) / 2 : 2 * mid[k] - xs[k + 1], a + near / 2,
                b - near / 2);
        else xs[k] = how[k] == PB_LEFT ? b - near : a + (b - a) * .4f;
    }
}

static float level_at(const struct work *w, float x0, float x1, float a, float b,
    float other) {  // a line or the edge of a colour between a and b
    float best = other;
    int good = 0;
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if ((m->kind != MK_LEVEL && m->kind != MK_BOX) || MIN(m->x1, x1) - MAX(m->x0, x0) < .1f * (x1 - x0)) continue;
        if (m->kind == MK_BOX && m->y1 - m->y0 < 5) continue;
        for (int k = 0; k < 2; k++) {
            float y = k ? m->y1 : m->y0;
            int how = m->kind == MK_LEVEL ? 1 : 2;
            if (y >= a && y <= b && how >= good) best = y, good = how;
        }
    }
    return best;
}

// rule: level lines that divide the rows. AS_TABLE: it is one. Without `out` it only says what it would be
static int text_table(
    struct work *w, struct item **it, int n, const float *rule, int nrule, bool sure, struct pblock *out) {
    struct column c[64];
    struct trow *r;
    float least = 3;
    qsort(it, n, sizeof(*it), by_base);
    int nr = rows_in(w, it, n, &r), nc, most = 0;
    if (nr < 2) return AS_COLUMNS;
    // pieces that are alone in their row may lie across all columns
    struct item **v = mem_get(&w->mem, (n + 1) * sizeof(*v));
    int m = 0;
    for (int i = 0; i < n; i++)
        if (it[i]->p && r[it[i]->p->row].n > 1) v[m++] = it[i];
    if (m < 4) return AS_COLUMNS;
    nc = columns_in(w, v, m, least, 0, c, 64);
    for (int i = 0; i < nr; i++) most += r[i].n > 1;
    for (int t = 1; t <= (sure ? MAX(1, nr / 7)
                                 : most < 6 ? 0
                                            : MAX(1, most / 10));
        t++) {  // some titles lie across several columns
        struct column d[64];
        int k = columns_in(w, v, m, least, t, d, 64);
        if (k <= nc) continue;
        bool own = true;
        if (!sure) {
            count_columns(w, v, m, d, k);
            for (int i = 0; i < k && own; i++) own = d[i].n >= MAX(3, .3f * most);
            for (int i = 0; i < k; i++) d[i] = (struct column){ .x0 = d[i].x0, .x1 = d[i].x1 };
        }
        if (own) nc = k, memcpy(c, d, sizeof(c));
    }
    if (nc < 2) return AS_COLUMNS;
    count_columns(w, v, m, c, nc);
    int how = judge(w, v, m, c, nc, nr, nrule);
    if (how != AS_TABLE || !out) return how;
    float xs[66], x1 = -1e9f, x0 = 1e9f;
    for (int i = 0; i < n; i++) x0 = MIN(x0, it[i]->x0), x1 = MAX(x1, it[i]->x1);
    borders(w, v, m, c, nc, x0, x1, r[0].y0, r[nr - 1].y1, xs);
    // which rows are one: text that goes on in the next line
    int *row = mem_get(&w->mem, (nr + 1) * sizeof(int)), rows = 0;
    u64 *has = mem_get(&w->mem, (nr + 1) * sizeof(u64));
    memset(has, 0, (nr + 1) * sizeof(u64));
    for (int i = 0; i < n; i++) {
        struct piece *p = it[i]->p;
        for (int k = 0; k < nc; k++)
            if (p->x1 > xs[k] + 1.5f && p->x0 < xs[k + 1] - 1.5f) has[p->row] |= 1ull << k;
    }
    float *d = mem_get(&w->mem, (nr + 1) * sizeof(float)), usual = 1e9f;
    int nd = 0, between = 0;
    for (int i = 1; i < nr; i++)
        if (has[i] & 1 && has[i - 1] & 1) d[nd++] = r[i].base - r[i - 1].base;
    if (nd) usual = middle(d, nd);
    for (int k = 0; k + 1 < nrule; k++) between++;
    bool ruled = between >= 3 && nr <= between * 3 && nrule > 3;
    for (int i = 0; i < nr; i++) {
        bool more = false;
        if (i) {
            float step = r[i].base - r[i - 1].base, z = MIN(r[i].size, r[i - 1].size);
            bool cut = false;
            for (int k = 0; k < nrule && !cut; k++)
                cut = rule[k] > r[i - 1].base - z * .3f && rule[k] < r[i].base - z * .3f;
            if (cut) more = false;
            else if (ruled) more = true;
            else {
                u64 up = 0;
                for (int k = i - 1; k >= 0 && row[k] == rows - 1; k--) up |= has[k];
                bool sub = !(has[i] & ~up) && has[i] != up;
                more = sub && step < 1.5f * z && (!(has[i] & 1) || step < usual * .87f);
            }
        }
        if (!more) rows++;
        row[i] = rows - 1;
    }
    if (rows < 2) return AS_COLUMNS;
    float *ys = mem_get(&w->mem, (rows + 2) * sizeof(float));
    struct tcell *k = mem_get(&w->mem, rows * nc * sizeof(*k));
    for (int i = 0; i < rows; i++)
        for (int q = 0; q < nc; q++) k[i * nc + q] = (struct tcell){ .r = i, .c = q, .span = 1, .down = 1 };
    ys[0] = level_at(w, xs[0], xs[nc], r[0].y0 - 12, r[0].y0 + 1, r[0].y0);
    for (int i = 1; i < nr; i++)
        if (row[i] != row[i - 1])
            ys[row[i]] = level_at(w, xs[0], xs[nc], r[i - 1].y1 - 2, r[i].y0 + 2, (r[i - 1].y1 + r[i].y0) / 2);
    ys[rows] = level_at(w, xs[0], xs[nc], r[nr - 1].y1 - 1, r[nr - 1].y1 + 12, r[nr - 1].y1);
    float *sz = mem_get(&w->mem, (n + 1) * sizeof(float));
    for (int i = 0; i < n; i++) sz[i] = it[i]->p->size;
    float usual_size = middle(sz, n);
    for (int i = 0; i < n; i++) {
        struct piece *p = it[i]->p;
        for (struct piece *q = p, *more; q; q = more) {
            more = NULL;
            int a = 0, z;
            while (a + 1 < nc && q->x0 > xs[a + 1] - 1.5f) a++;
            for (z = a; z + 1 < nc && q->x1 > xs[z + 1] + 1.5f; z++) {}
            if (z > a && r[p->row].n > 1 &&
                q->size < 1.15f * usual_size) {  // two words that belong to different columns stand near each other
                const struct pch *t = w->t->c;
                for (int b = q->a + 1; b + 1 < q->a + q->n && !more; b++)
                    if (t[b].u == ' ' && t[b].x < c[a + 1].x0 + 1 && t[b].x + t[b].w > c[a].x1 - 1 &&
                        t[b].w > .25f * t[b].size && (t[b].w > .45f * t[b].size || t[b - 1].op != t[b + 1].op)) {
                        more = cut_piece(w, q, b);
                        if (more->gone) more = NULL;
                        z = a;
                    }
            }
            struct tcell *t = &k[row[p->row] * nc + a];
            while (t->span == 0) t--;
            if (z > a) t->span = MAX(t->span, z - a + 1);
            for (int s = 1; s < t->span; s++) t[s].span = 0;
            cell_piece(t, q);
        }
    }
    int nk = 0;
    for (int i = 0; i < rows * nc; i++) {  // cells below wide ones go away
        if (!k[i].span) {
            struct tcell *b = &k[nk - 1];
            for (struct piece *p = k[i].list, *next; p; p = next) next = p->next, cell_piece(b, p);
            continue;
        }
        k[nk++] = k[i];
        k[nk - 1].end = NULL;
        for (struct piece *p = k[nk - 1].list; p; p = p->next) k[nk - 1].end = &p->next;
    }
    for (int i = 0; i < nk; i++)
        k[i].shade = shade_at(w, xs[k[i].c], ys[k[i].r], xs[k[i].c + k[i].span], ys[k[i].r + 1]);
    bool lines = ruled || nrule > rows / 2 + 1;
    *out = table_of(w, k, nk, xs, nc, ys, rows, lines, lines, 0);
    for (int i = 0; i < w->nm; i++) {  // colours below its rows
        struct mark *q = &w->m[i];
        if (q->kind == MK_BOX && q->y0 >= ys[0] - 6 && q->y1 <= ys[rows] + 6 && q->x1 > x0 && q->x0 < x1)
            q->used = true;
    }
    return AS_TABLE;
}

// ---- lines
// ------------------------------------------------------------------------------------------------------------------
struct tline {  // pieces on the same base line, from left to right
    struct piece **p;
    int n, a;  // a: the first letter behind the mark
    float x0, y0, x1, y1, base, size, text,
        word;  // text: where the words start behind the mark; word: how wide the first one is
    char mark[24];
    u8 sort;  // of the mark: 1 a sign, 2 a number with room behind it, 3 one without
    bool bold, rtl, start;
    int letters;
    u32 first, last;
};

static bool letter(u32 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c != 0xD7 && c != 0xF7 && c < 0x2000) ||
        c > 0x2E80;
}
static bool small(u32 c) {
    return (c >= 'a' && c <= 'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7) || (c >= 0x100 && c < 0x180 && c & 1) ||
        (c >= 0x3B1 && c <= 0x3C9) || (c >= 0x430 && c <= 0x45F);
}
static bool asian(u32 c) {
    return (c >= 0x2E80 && c < 0xAC00) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0) || c >= 0x20000;
}
static bool from_right(u32 c) {
    return (c >= 0x590 && c < 0x900) || (c >= 0xFB1D && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF);
}

static bool sign(u32 c) {  // stands in front of the entries of a list
    static const u16 S[] = { 0x2022, 0x25E6, 0x25AA, 0x25AB, 0x25CF, 0x25CB, 0x25A0, 0x25A1, 0x2023, 0x2043, 0x27A2,
        0x2713, 0x2714, 0x2756, 0x25C6, 0x25C7, 0x25BA, 0x25B6, 0x25B8, 0x2192, 0x2605, 0x2606, 0x2717, 0x2718, 0x261E,
        0x2610, 0x2611, 0x2612, 0xB7, 0x203A, 0x276F, 0x2794, 0x279C, 0x25C9, 0x2666, 0x25FE, 0x25FC, 0x2B1B, 0x2219,
        0x22C5, 0x2751, 0x2752, 0x274F, 0x2B9A, 0x27A4 };
    for (int i = 0; i < LEN(S); i++)
        if (S[i] == c) return true;
    return c >= 0xF020 && c <= 0xF0FF;
}
static bool dash(u32 c) {
    return c == '-' || c == '*' || c == 0x2013 || c == 0x2014 || c == 0x2212 || c == 'o' || c == 0x2010;
}

static bool numbered(const char *s) {  // 3. 12) (a) iv. B) 1.2 1.2.3.
    bool open = *s == '(';
    if (open) s++;
    int n = 0, dots = 0;
    if (isdigit((u8)*s)) {
        bool part = true;  // 2.50 and 0.8 are amounts, 2.5 may be a part of chapter 2
        for (const char *p = s; isdigit((u8)*p);) {
            int v = atoi(p);
            part &= *p != '0' && v < 60;
            while (isdigit((u8)*p)) p++;
            p += *p == '.' && isdigit((u8)p[1]);
        }
        while (isdigit((u8)*s) || (*s == '.' && isdigit((u8)s[1]))) dots += *s == '.', s++, n++;
        if (n > 3 + 3 * dots || (dots && !part)) return false;
    } else if (strspn(s, "ivxlc") > 1 || strspn(s, "IVXLC") > 1) {
        n = MAX(strspn(s, "ivxlc"), strspn(s, "IVXLC")), s += n;
        if (n > 6) return false;
    } else if (isalpha((u8)*s)) s++;
    else return false;
    if (open) return !strcmp(s, ")");
    return !strcmp(s, ".") || !strcmp(s, ")") || !strcmp(s, ".)") || (dots && !*s);
}

static void find_mark(const struct work *w, struct tline *l) {
    const struct pch *c = w->t->c;
    const struct piece *p = l->p[0];
    int i = p->a, end = p->a + p->n, k = 0;
    char t[24];
    l->a = i, l->text = l->x0, l->sort = 0, *l->mark = 0;
    if (l->rtl) return;
    while (i < end && c[i].u != ' ' && c[i].u != 0xA0 && k < 14) k += put_u8(t + k, c[i].u), i++;
    t[k] = 0;
    if (k >= 14) return;
    float at = c[i - 1].x + c[i - 1].w;
    while (i < end && (c[i].u == ' ' || c[i].u == 0xA0)) i++;
    if (i == end) {
        if (l->n < 2) return;
        i = l->p[1]->a, p = l->p[1];
    }
    float gap = c[i].x - at, z = l->size;
    u32 u = c[l->a].u;
    int one = put_u8((char[8]){ 0 }, u);
    if (k == one && u == 0xA5 && letter(c[i].u))
        u = 0x2022, strcpy(t, "•");  // the dot of a Mac, read as if it came from Windows
    if (k == one &&
        (sign(u) || (dash(u) && gap > .2f * z && (letter(c[i].u) || gap > .8f * z) && (u != 'o' || gap > .55f * z)))) {
        if (gap < .1f * z || gap > 7 * z) return;
        l->sort = 1;
    } else if (numbered(t) && gap > .1f * z && gap < 7 * z) l->sort = gap > .55f * z ? 2 : 3;
    else return;
    if (sign(c[i].u)) {
        l->sort = 0;
        return;
    }
    snprintf(l->mark, sizeof(l->mark), "%s", t);
    l->a = i, l->text = c[i].x;
}

static void line_look(struct work *w, struct tline *l) {
    const struct pch *c = w->t->c;
    int most = 0, right = 0;
    l->x0 = l->y0 = 1e9f, l->x1 = l->y1 = -1e9f, l->letters = 0, l->bold = true;
    for (int i = 0; i < l->n; i++) {
        const struct piece *p = l->p[i];
        l->x0 = MIN(l->x0, p->x0), l->x1 = MAX(l->x1, p->x1), l->y0 = MIN(l->y0, p->y0), l->y1 = MAX(l->y1, p->y1);
        l->letters += p->letters, l->bold &= p->bold;
        if (p->letters > most) most = p->letters, l->size = p->size, l->base = p->base;
        for (int k = p->a; k < p->a + p->n; k++) right += from_right(c[k].u);
    }
    l->rtl = right * 2 > l->letters;
    for (int i = 1; i < l->n; i++)
        for (int k = i; k > 0 && (l->rtl ? l->p[k]->x0 > l->p[k - 1]->x0 : l->p[k]->x0 < l->p[k - 1]->x0); k--) {
            struct piece *t = l->p[k];
            l->p[k] = l->p[k - 1], l->p[k - 1] = t;
        }
    find_mark(w, l);
}

static void line_end(
    const struct work *w, struct tline *l) {  // the first word behind the mark, the first and the last letter
    const struct pch *c = w->t->c;
    const struct piece *p = l->p[l->n - 1];
    l->last = c[p->a + p->n - 1].u, l->first = c[l->a].u;
    int i = l->a, pi = 0;
    while (pi < l->n && !(i >= l->p[pi]->a && i < l->p[pi]->a + l->p[pi]->n)) pi++;
    p = l->p[MIN(pi, l->n - 1)];
    while (i < p->a + p->n && c[i].u != ' ' && !(asian(c[i].u) && i > l->a)) i++;
    l->word = fabsf(c[i - 1].x + c[i - 1].w - c[l->a].x);
}

static int piece_order(const void *a, const void *b) {
    const struct piece *x = *(struct piece *const *)a, *y = *(struct piece *const *)b;
    return x->base < y->base ? -1 : x->base > y->base ? 1 : cmp_float(&x->x0, &y->x0);
}

static struct tline *lines_of(struct work *w, struct piece **v, int n, int *count) {
    qsort(v, n, sizeof(*v), piece_order);
    struct tline *l = mem_get(&w->mem, (n + 1) * sizeof(*l));
    int k = 0;
    for (int i = 0, j; i < n; i = j) {
        float base = v[i]->base;
        for (j = i + 1; j < n && v[j]->base - base <= .42f * MIN(v[j]->size, v[i]->size);) j++;
        l[k] = (struct tline){ .p = v + i, .n = j - i };
        line_look(w, &l[k++]);
    }
    for (int i = 0; i + 1 < k;) {  // raised letters far from their line, words of another size
        struct tline *a = &l[i], *b = a + 1;
        float o = MIN(a->y1, b->y1) - MAX(a->y0, b->y0);
        bool one = o > .5f * MIN(a->y1 - a->y0, b->y1 - b->y0);
        for (int x = 0; x < a->n && one; x++)
            for (int y = 0; y < b->n && one; y++)
                one = MIN(a->p[x]->x1, b->p[y]->x1) - MAX(a->p[x]->x0, b->p[y]->x0) < 1;
        if (!one) {
            i++;
            continue;
        }
        a->n += b->n;  // they lie one behind the other
        line_look(w, a);
        memmove(b, b + 1, (k - i - 2) * sizeof(*l)), k--;
    }
    for (int i = 0; i < k; i++) line_end(w, &l[i]);
    *count = k;
    return l;
}

// ---- paragraphs
// ---------------------------------------------------------------------------------------------------------------
struct write {
    struct text s;
    struct pbrun *r;
    int nr, cr;
    struct {
        float x0, x1;
        bool dots;
    } t[8];  // the text behind each tab
    int nt;
    float wide;
};

static void out(struct write *o, const char *s, int n, struct pbrun look) {
    struct pbrun *l = o->nr ? &o->r[o->nr - 1] : NULL;
    tx_add(&o->s, s, n);
    look.n = n;
    if (l && l->rgb == look.rgb && l->hi == look.hi && l->size == look.size && l->fl == look.fl &&
        l->font == look.font && l->link == look.link) {
        l->n += n;
        return;
    }
    if (o->nr == o->cr && !(o->r = realloc(o->r, (o->cr = o->cr * 2 + 4) * sizeof(*o->r)))) abort();
    o->r[o->nr++] = look;
}

static void out_cut(struct write *o, int n) {  // the last n bytes go away
    o->s.n -= n;
    while (n && o->nr) {
        struct pbrun *l = &o->r[o->nr - 1];
        int k = MIN(n, l->n);
        l->n -= k, n -= k;
        if (!l->n) o->nr--;
    }
}

static void write_tab(struct write *o, struct pbrun q, bool dots) {
    out(o, "\t", 1, q);
    if (o->nt < LEN(o->t)) o->t[o->nt].x0 = 1e9f, o->t[o->nt].x1 = -1e9f, o->t[o->nt++].dots = dots;
}

static void write_line(struct work *w, struct write *o, const struct tline *l, float size) {
    const struct pch *c = w->t->c;
    struct pbrun q = { .size = size };
    bool first = true;
    float at = 0;
    for (int k = 0; k < l->n; k++) {
        const struct piece *p = l->p[k];
        int i = p->a, end = p->a + p->n;
        if (first && !(l->a >= i && l->a < end) && *l->mark) continue;  // the mark
        if (first && *l->mark) i = l->a;
        if (!first) {
            float gap = l->rtl ? at - p->x1 : p->x0 - at;
            bool tab = gap > 1.5f * l->size;
            if (o->s.n && o->s.s[o->s.n - 1] != ' ' && o->s.s[o->s.n - 1] != '\t') {
                if (tab) write_tab(o, q, false);
                else out(o, " ", 1, q);
            }
        }
        at = l->rtl ? p->x0 : p->x1;
        for (; i < end; i++) {
            u32 u = c[i].u;
            if (u < 32 || u == 0xFFFD || (u >= 0xFE00 && u < 0xFE10) || u == 0xFEFF) continue;
            if (u == 0xAD && i + 1 < end) continue;
            if (u == 0xA0 && !(i + 1 < end && c[i + 1].u < 128 && ispunct(c[i + 1].u))) u = ' ';
            if (u >= 0x2000 && u <= 0x200A) u = ' ';
            if (u == 0xD5 && i > p->a && i + 1 < end && small(c[i - 1].u) && small(c[i + 1].u)) u = 0x2019;
            if (u == '.' || u == 0x2026 || u == 0xB7 || u == '_') {  // dots that lead to a number on the right
                int e = i, n = 0;
                while (e < end && (c[e].u == u || c[e].u == ' ')) n += c[e].u == u, e++;
                if (n >= (u == 0x2026 ? 3 : 6) && u != '_' && e - i < n * 3) {
                    while (o->s.n && o->s.s[o->s.n - 1] == ' ') out_cut(o, 1);
                    if (e < end || k + 1 < l->n) write_tab(o, q, true);
                    i = e - 1;
                    first = false;
                    continue;
                }
            }
            const struct look *h = &w->k[i];
            struct pbrun r = { .rgb = c[i].rgb & 0xFFFFFF,
                .hi = h->hi,
                .link = h->link,
                .fl = h->fl,
                .font = c[i].font,
                .size = roundf(c[i].size * 2) / 2 };
            if (fabsf(c[i].size - size) < .4f) r.size = size;
            if (r.font < w->o->nfont && w->signs[r.font] && o->nr)
                r.font = q.font;  // other fonts have these letters, too
            if (c[i].flags & PT_BOLD) r.fl |= PB_BOLD;
            if (c[i].flags & PT_ITALIC) r.fl |= PB_ITALIC;
            float up = l->base - c[i].y;
            if (c[i].size < l->size * .86f && fabsf(up) < l->size) {
                if (up > .16f * l->size) r.fl |= PB_SUPER, r.size = size;
                else if (up < -.07f * l->size) r.fl |= PB_SUB, r.size = size;
            } else if (fabsf(up) > .24f * l->size && fabsf(up) < .7f * l->size) r.fl |= up > 0 ? PB_SUPER : PB_SUB;
            if (u == ' ') {
                if (!o->s.n || o->s.s[o->s.n - 1] == ' ' || o->s.s[o->s.n - 1] == '\t') continue;
                if (!first || o->nr)
                    r.fl = q.fl & (h->fl | ~(PB_UNDER | PB_STRIKE)), r.font = q.font, r.size = q.size, r.rgb = q.rgb;
            }
            char t[8];
            out(o, t, put_u8(t, u), r);
            if (u != ' ' && !(r.fl & (PB_SUPER | PB_SUB))) o->wide += c[i].w;
            if (o->nt && u != ' ')
                o->t[o->nt - 1].x0 = MIN(o->t[o->nt - 1].x0, c[i].x),
                             o->t[o->nt - 1].x1 = MAX(o->t[o->nt - 1].x1, c[i].x + c[i].w);
            q = r, first = false;
        }
    }
}

static void next_line(struct write *o, const struct tline *a, const struct tline *b) {  // what stands between two lines
    char *s = o->s.s;
    int n = o->s.n;
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) out_cut(o, 1), n--;
    if (!n || !o->nr) return;
    struct pbrun q = o->r[o->nr - 1];
    q.fl &= ~(PB_UNDER | PB_STRIKE | PB_SUPER | PB_SUB);
    if (a->last == 0xAD || a->last == '-' || a->last == 0x2010) {
        int len = a->last == '-' ? 1 : a->last == 0xAD ? 2 : 3;
        bool word = n > len && ((u8)s[n - len - 1] >= 0x80 || isalpha((u8)s[n - len - 1]));
        if (word && (small(b->first) || a->last == 0xAD)) out_cut(o, len);
        else if (!word && !(b->first >= '0' && b->first <= '9'))
            out(o, " ", 1, q);  // 2025-2026 and -23 % stay together
        return;
    }
    if ((asian(a->last) && asian(b->first)) || a->last == '/') return;
    out(o, " ", 1, q);
}

// lines a..b-1 are a paragraph of the column x0..x1
static struct pbpara *para_of(struct work *w, struct tline *l, int all, int a, int b, float x0, float x1, int align) {
    struct pbpara *p = calloc(1, sizeof(*p));
    if (!p) abort();
    struct write o = { 0 };
    struct tline *f = &l[a];
    float sum = 0, most = 0;
    for (int i = a; i < b; i++)  // the size of most letters
        if (l[i].letters > most) most = l[i].letters, p->size = l[i].size;
    p->size = roundf(p->size * 2) / 2;
    p->x0 = p->y0 = 1e9f, p->x1 = p->y1 = -1e9f;
    float rest = 1e9f, end = -1e9f;
    for (int i = a; i < b; i++) {
        p->x0 = MIN(p->x0, l[i].x0), p->y0 = MIN(p->y0, l[i].y0), p->x1 = MAX(p->x1, l[i].x1),
        p->y1 = MAX(p->y1, l[i].y1);
        if (i > a) sum += l[i].base - l[i - 1].base, rest = MIN(rest, l[i].x0), next_line(&o, &l[i - 1], &l[i]);
        if (i + 1 < b) end = MAX(end, l[i].x1);
        write_line(w, &o, &l[i], p->size);
    }
    for (int k = 0; k < o.nt && k < LEN(p->tab) && !f->rtl && b == a + 1; k++) {
        float s = o.t[k].x0, e = o.t[k].x1;
        if (e < s) break;
        bool right = o.t[k].dots || fabsf(e - x1) < 3, mid = !right && fabsf((s + e) / 2 - (x0 + x1) / 2) < 3;
        for (int i = a - 1; i <= b && k + 1 == o.nt && !right; i += 2) {  // numbers that end below each other
            if (i < 0 || i >= all || l[i].n < 2 || l[i].rtl) continue;
            const struct piece *q = l[i].p[l[i].n - 1];
            right = fabsf(q->x1 - e) < .8f && fabsf(q->x0 - s) > 1.5f;
        }
        p->tab[p->ntab++] = (struct pbtab){ (right ? e
                                                    : mid ? (s + e) / 2
                                                          : s) -
                x0,
            right     ? 2
                : mid ? 1
                      : 0,
            o.t[k].dots };
    }
    while (o.s.n && (o.s.s[o.s.n - 1] == ' ' || o.s.s[o.s.n - 1] == '\t')) out_cut(&o, 1);
    if (!o.s.s) tx_add(&o.s, "", 0);
    p->s = o.s.s, p->n = o.s.n, p->r = o.r, p->nr = o.nr;
    p->lines = b - a, p->lead = b - a > 1 ? sum / (b - a - 1) : 0;
    p->b0 = w->t->c[f->a].y,
    p->b1 = w->t->c[l[b - 1].a].y;  // of the words: marks of lists are often a little higher or lower
    if (fabsf(p->b0 - f->base) > .2f * f->size) p->b0 = f->base;
    if (fabsf(p->b1 - l[b - 1].base) > .2f * l[b - 1].size) p->b1 = l[b - 1].base;
    p->text = f->text, p->align = align, p->rtl = f->rtl, p->wide = o.wide;
    memcpy(p->mark, f->mark, sizeof(p->mark));
    if (*p->mark && f->p[0]->n) p->mrgb = w->t->c[f->p[0]->a].rgb & 0xFFFFFF;
    float from = p->lines > 1 ? rest : f->text;
    if (*p->mark && fabsf(from - f->text) < 1.2f * p->size) from = f->text;
    p->left = align == PB_CENTER || align == PB_RIGHT ? 0 : MAX(0, from - x0),
    p->first = align == PB_CENTER || align == PB_RIGHT ? 0 : f->x0 - from;
    if (p->left < 2.5f) p->left = 0;
    if (fabsf(p->first) < 2.5f) p->first = 0;
    if (p->lines == 1 && !*p->mark && p->left > 0 && p->left < 42 && w->bk && !w->bk->nband) p->first = p->first;
    p->right = align == PB_JUSTIFY && end > 0 && x1 - end > 7 ? x1 - end : 0;
    p->goes = small(f->first) && !*p->mark, p->full = l[b - 1].x1 > MAX(end, x1) - 2.2f * p->size;
    p->turn = f->p[0]->turn;
    return p;
}

static bool ends(u32 c) {
    return c == '.' || c == '!' || c == '?' || c == ':' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F || c == 0x2026;
}

static bool ruled_between(const struct work *w, const struct tline *a, const struct tline *b) {
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if (m->kind != MK_LEVEL || m->used || m->dot) continue;
        if (m->y0 > a->base + .12f * a->size && m->y0 < b->base - .55f * b->size &&
            MIN(m->x1, a->x1) - MAX(m->x0, a->x0) > .5f * MIN(a->x1 - a->x0, m->x1 - m->x0) && m->x1 - m->x0 > 20)
            return true;
    }
    return false;
}

static u32 box_color(const struct work *w, const float *b) {  // the colour that a paragraph stands on
    u32 c = 0;
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if (m->kind != MK_BOX || m->used || m->x0 > b[0] + 2 || m->x1 < b[2] - 2 || m->y0 > b[1] + 3 ||
            m->y1 < b[3] - 3)
            continue;
        if ((m->x1 - m->x0) * (m->y1 - m->y0) > .8f * w->w * w->h) continue;
        c = white(m->rgb) ? 0 : m->rgb ? m->rgb : 0x000001;
    }
    return c;
}

static bool in_order(const char *a, const char *b) {  // 3. and 4.; b) and c)
    while (*a == '(' && *b == '(') a++, b++;
    if (isdigit((u8)*a) && isdigit((u8)*b)) {
        const char *x = a, *y = b;
        for (const char *p = a; isdigit((u8)*p) || *p == '.'; p++)
            if (*p == '.' && isdigit((u8)p[1])) x = p + 1;
        for (const char *p = b; isdigit((u8)*p) || *p == '.'; p++)
            if (*p == '.' && isdigit((u8)p[1])) y = p + 1;
        return atoi(y) == atoi(x) + 1 || (atoi(y) == 1 && y > b);
    }
    if (isalpha((u8)*a) && isalpha((u8)*b))
        return b[0] == a[0] + 1 ||
            (strspn(a, "ivxIVX") && strspn(b, "ivxIVX") && strcspn(a, ".)") + 3 > strcspn(b, ".)"));
    return false;
}

static int last_number(const struct work *w, const struct tline *l) {  // the number of a page at the end of a line
    const struct piece *p = l->p[l->n - 1];
    const struct pch *c = w->t->c;
    int i = p->a + p->n - 1, v = 0, n = 0;
    for (int m = 1; i >= p->a && c[i].u >= '0' && c[i].u <= '9' && n < 5; i--, n++, m *= 10) v += (c[i].u - '0') * m;
    if (!n) {  // the pages in front of the first chapter: xiii
        while (i > p->a && n < 8 && (c[i].u == 'i' || c[i].u == 'v' || c[i].u == 'x')) i--, n++;
        return n && c[i].u == ' ' && l->letters > n + 2 ? 0 : -1;
    }
    if (!n || n > 4 || l->letters < n + 2) return -1;
    return i < p->a || c[i].u == ' ' || c[i].u == '.' ? v : -1;
}

// lines without anything between them; x0..x1: the column
static bool typed(const struct tline *l) {  // all letters are of the same width
    for (int i = 0; i < l->n; i++)
        if (!l->p[i]->mono) return false;
    return l->n > 0;
}

static void paragraphs(struct work *w, struct tline *l, int n, float x0, float x1) {
    if (n < 1) return;
    int flow = ++w->flow, had = w->to->n;
    // numbers that may be there by accident: others before or behind them count
    for (int i = 0; i < n; i++) {
        if (l[i].sort < 2) continue;
        bool ok = l[i].sort == 2, near = false;
        for (int k = i + 1; k < n && k < i + 40 && !near; k++)
            if (l[k].sort >= 2) near = in_order(l[i].mark, l[k].mark) && fabsf(l[k].x0 - l[i].x0) < 1.2f * l[i].size;
        for (int k = i - 1; k >= 0 && k > i - 40 && !near; k--)
            if (*l[k].mark && l[k].sort >= 2)
                near = in_order(l[k].mark, l[i].mark) && fabsf(l[k].x0 - l[i].x0) < 1.2f * l[i].size;
        if (l[i].sort == 3 && !near &&
            !(i + 1 < n && fabsf(l[i + 1].x0 - l[i].text) < 1.5f && l[i + 1].x0 > l[i].x0 + 4))
            ok = false;
        else if (l[i].sort == 3) ok = true;
        if (l[i].size > w->body * 1.12f && l[i].size > 1) ok = false;  // a heading keeps its number
        if (l[i].bold && !(i && l[i - 1].bold && near) && l[i].x1 < x1 - 3 * l[i].size) ok = false;
        if (!ok) *l[i].mark = 0, l[i].sort = 0, l[i].a = l[i].p[0]->a, l[i].text = l[i].x0, line_end(w, &l[i]);
    }
    // a number that takes all the room up to the text: 10.Ten
    for (int i = 1; i < n; i++) {
        int k = i - 1, len = 0;
        if (*l[i].mark || l[i].rtl) continue;
        while (k >= 0 && k > i - 12 && !*l[k].mark) k--;
        if (k < 0 || !*l[k].mark || l[k].sort < 2) continue;
        const struct piece *p = l[i].p[0];
        const struct pch *c = w->t->c;
        int a = p->a;
        char t[24];
        for (; a < p->a + p->n && c[a].x < l[k].text - .6f && len < 14; a++) len += put_u8(t + len, c[a].u);
        t[len] = 0;
        if (!len || a >= p->a + p->n || fabsf(c[a].x - l[k].text) > 2.5f || !numbered(t) || !in_order(l[k].mark, t))
            continue;
        strcpy(l[i].mark, t), l[i].sort = 2, l[i].a = a, l[i].text = c[a].x;
    }
    // small dots and boxes that are drawn in front of a line
    for (int i = 0; i < n && !(w->what & PBW_SLIDE); i++) {  // on slides they stay what they are
        if (l[i].sort || l[i].rtl) continue;
        for (int k = 0; k < w->nm; k++) {
            struct mark *m = &w->m[k];
            if (m->kind != MK_SMALL || m->used || m->x1 > l[i].x0 + 1 || m->x0 < l[i].x0 - 4 * l[i].size ||
                m->x1 - m->x0 > 1.1f * l[i].size)
                continue;
            float mid = (m->y0 + m->y1) / 2;
            if (mid < l[i].base - .85f * l[i].size || mid > l[i].base + .1f * l[i].size) continue;
            bool big = m->x1 - m->x0 > .55f * l[i].size;
            strcpy(l[i].mark, m->filled ? (m->round ? "•" : "▪") : m->round ? "○" : big ? "☐" : "▫");
            l[i].sort = 1, l[i].x0 = MIN(l[i].x0, m->x0), m->used = true;
            break;
        }
    }
    // the right edge that many lines share
    float edge = 0;
    int shared = 0;
    for (int i = 0; i < n; i++) {
        int same = 0;
        for (int k = MAX(0, i - 60); k < MIN(n, i + 60); k++)
            same += fabsf(l[k].x1 - l[i].x1) < 1.3f && l[k].letters > 8;
        if (same > shared || (same == shared && l[i].x1 > edge)) shared = same, edge = l[i].x1;
    }
    if (shared < 3 || shared < MIN(n, 60) * .2f || edge > x1 + 2 || edge < x0 + .5f * (x1 - x0)) edge = 0;
    if (edge && x1 - edge < 60) x1 = edge;
    // the usual step from line to line
    float *r = mem_get(&w->mem, (n + 1) * sizeof(float)), usual = w->lead;
    int nr = 0;
    float full = edge ? edge : x1;
    for (int i = 1; i < n; i++)
        if (fabsf(l[i].size - l[i - 1].size) < .08f * l[i].size &&
            (l[i - 1].x1 > full - 5 * l[i].size || (l[i].base - l[i - 1].base) < 1.5f * l[i].size))
            r[nr++] = (l[i].base - l[i - 1].base) / l[i].size;
    if (nr) {
        qsort(r, nr, sizeof(*r), cmp_float);
        float q = r[nr / 4];
        int same = 0;
        for (int i = 0; i < nr; i++) same += fabsf(r[i] - q) < .06f * q;
        if (!usual || q < usual || (same >= 3 && same > nr / 3 && q < 2.6f)) usual = q;
    }
    if (!usual || usual > 2.6f) usual = 1.2f;
    for (int a = 0, b; a < n; a = b) {
        for (b = a + 1; b < n; b++) {
            struct tline *p = &l[b - 1], *q = &l[b];
            float z = MAX(p->size, q->size);
            if (fabsf(p->size - q->size) > .08f * z || (q->base - p->base) / z > usual * 1.14f + .04f ||
                p->rtl != q->rtl || ruled_between(w, p, q))
                break;
        }
        // lines a..b-1 stand close below each other
        struct tline *g = l + a;
        int k = b - a, cl = 0, cr = 0, cc = 0, nc = 0;
        float *v = mem_get(&w->mem, k * 4 * sizeof(float)), *s = v + k * 3, limit = -1e9f, wide = 0, lo = 1e9f, sl, sr,
              sc;
        for (int i = 0; i < k; i++) {
            limit = MAX(limit, g[i].x1), wide = MAX(wide, g[i].x1 - g[i].x0), lo = MIN(lo, g[i].x0);
            if (g[i].sort) continue;
            v[nc] = g[i].x0, v[k + nc] = g[i].x1, v[2 * k + nc] = (g[i].x0 + g[i].x1) / 2, nc++;
        }
        int align = PB_LEFT;
        if (nc > 1) {
            memcpy(s, v, nc * sizeof(float)), sl = middle(s, nc);
            memcpy(s, v + k, nc * sizeof(float)), sr = middle(s, nc);
            memcpy(s, v + 2 * k, nc * sizeof(float)), sc = middle(s, nc);
            float spread = 0;
            for (int i = 0; i < nc; i++)
                cl += fabsf(v[i] - sl) < 1.6f, cr += fabsf(v[k + i] - sr) < 1.6f,
                    cc += fabsf(v[2 * k + i] - sc) < MAX(1.8f, .32f * g->size), spread = MAX(spread, fabsf(v[i] - sl));
            if (nc == k && cc == nc && spread > 3 && cl < nc * .75f + .5f) align = PB_CENTER;
            else if (nc == k && cr >= nc * .9f && cl < nc * .5f + .6f && spread > 6 && cr > cl && nc > 2)
                align = PB_RIGHT;
            else if (nc == k && cr == nc && nc == 2 && cl < 2 && spread > 12 && g[0].x0 > x0 + .3f * (x1 - x0))
                align = PB_RIGHT;
        }
        if (edge) limit = limit < edge - 5 * g->size && k > 3 ? limit : edge;
        else if (k < 3 || (limit < x1 - 2 && limit > x1 - 2.5f * g->size))
            limit = MAX(limit, limit > x0 + .75f * (x1 - x0) ? x1 : limit);
        // where a line ended although the next word had room
        int early = 0, full = 0;
        for (int i = 1; i < k; i++) {
            float room = align == PB_CENTER ? wide - (g[i - 1].x1 - g[i - 1].x0)
                : align == PB_RIGHT         ? g[i - 1].x0 - lo
                                            : limit - g[i - 1].x1;
            g[i].start = room > g[i].word + .55f * g->size;
            if (g[i].rtl) g[i].start = g[i - 1].x0 - lo > g[i].word + .55f * g->size;
            if (!g[i].sort) early += g[i].start, full += !g[i].start;
        }
        if (k > 1 && k < 7 && !edge && align == PB_LEFT && limit < x0 + (k == 2 ? .7f : .55f) * (x1 - x0) &&
            g->size < 1.1f * w->body && (k == 2 || early)) {
            bool own = true;  // an address: every line stands for itself
            for (int i = 1; i < k && own; i++) own = !small(g[i].first) && !g[i].sort;
            for (int i = 1; i < k && own; i++)
                if (!g[i].start) g[i].start = true, early++;
        }
        bool verse = early >= 2 && early > full * 1.5f;
        int pages = 0, was = -1;  // a table of contents: numbers at the end that grow
        for (int i = 0; i < k; i++) {
            int v = last_number(w, &g[i]);
            if (v >= 0 && v >= was) pages++, was = v;
        }
        verse |= k > 1 && pages >= MAX(2, k * .7f);
        int code = 0, odd = 0;  // a program
        for (int i = 0; i < k && w->prose; i++) {
            bool any = false;
            for (int q = 0; q < g[i].n; q++)
                for (int a = g[i].p[q]->a; a < g[i].p[q]->a + g[i].p[q]->n && !any; a++)
                    any = w->t->c[a].u < 128 && strchr("{}[]();=<>_#$@&|\\/*+", w->t->c[a].u) && w->t->c[a].u;
            code += typed(&g[i]), odd += any;
        }
        verse |= k > 1 && code == k && odd * 2 >= k;
        // whose first lines stick out to the left
        int at = 0, in = 0, pairs = 0;
        for (int i = 0; i < k; i++) {
            bool out_ = g[i].x0 < lo + .5f * g->size;
            at += out_, in += !out_;
            pairs += i && !out_ && g[i - 1].x0 < lo + .5f * g->size && !g[i].start;
        }
        bool hang =
            align == PB_LEFT && at && in && g->x0 < lo + .5f * g->size && in >= at && pairs >= at - 1 && !g->sort;
        int from = 0;
        for (int i = 1; i <= k; i++) {
            bool fresh = i == k;
            if (!fresh) {
                struct tline *p = &g[i - 1], *q = &g[i];
                float d = q->x0 - p->x0, z = q->size;
                fresh = q->sort || verse || q->start;
                if (!fresh && align == PB_LEFT && !q->rtl) {
                    if (hang) fresh = q->x0 < lo + .5f * z;
                    else if (i - 1 == from) {
                        if (*p->mark)
                            fresh = fabsf(q->x0 - p->text) > .8f * z && fabsf(q->x0 - p->x0) > .5f * z && ends(p->last);
                        else if (d > .5f * z) fresh = ends(p->last) || d > 6 * z;
                    } else fresh = fabsf(q->x0 - g[i - 1].x0) > .5f * z;
                }
                if (!fresh && p->bold != q->bold &&
                    (limit - p->x1 > 3 * z || (i - 1 == from && p->bold && ends(p->last)) ||
                        (q->bold && ends(p->last)) ||
                        (q->bold && limit - q->x1 > 3 * z && (i + 1 == k || !g[i + 1].bold))))
                    fresh = true;
            }
            if (!fresh && w->prose && typed(&g[i - 1]) != typed(&g[i]) &&
                (align == PB_CENTER || limit - g[i - 1].x1 > 1.5f * g[i].size))
                fresh = true;
            if (!fresh) continue;
            int al = align;
            float wl = g[from].x0 - x0, wr = x1 - g[from].x1, room = x1 - x0;
            if (align == PB_LEFT && i - from > 1) {  // both edges are straight
                int even = 0, all = i - from - 1;
                for (int y = from; y + 1 < i; y++) even += fabsf(g[y].x1 - g[from].x1) < 1.3f;
                if (even == all && (all > 1 || (edge && fabsf(g[from].x1 - edge) < 1.3f && cr > k * .45f)) &&
                    g[i - 1].x1 < g[from].x1 + 1.3f && g[from].letters > 12)
                    al = PB_JUSTIFY;
            } else if (align == PB_LEFT && !g[from].sort && !g[from].rtl) {
                float z = g[from].size;
                bool alone = k == 1 || cl < k * .6f;
                if (alone && wl > 1.6f * z && fabsf(wl - wr) < MAX(.35f * z, .012f * room)) al = PB_CENTER;
                else if (alone && wr < 2.5f && wl > .3f * room) al = PB_RIGHT;
            }
            struct pbpara *p = para_of(w, l, n, a + from, a + i, x0, x1, al);
            int first = a + from;
            if (first)
                p->gap =
                    MAX(0, l[first].base - l[first - 1].base - usual * (.2f * l[first - 1].size + .8f * l[first].size));
            float box[4] = { p->x0, p->y0, p->x1, p->y1 };
            p->shade = box_color(w, box);
            if (p->n || *p->mark)
                block_add(w->to,
                    (struct pblock){
                        .kind = PB_PARA, .flow = flow, .x0 = p->x0, .y0 = p->y0, .x1 = p->x1, .y1 = p->y1, .p = p });
            else free(p->s), free(p->r), free(p);
            from = i;
        }
    }
    int even = 0, ragged = 0;  // two or three lines may end at the same place by accident: the others know better
    for (int i = had; i < w->to->n; i++) {
        const struct pbpara *p = w->to->b[i].p;
        if (p && p->lines > 2)
            *(p->align == PB_JUSTIFY ? &even : p->align == PB_LEFT ? &ragged : &(int){ 0 }) += p->lines - 1;
    }
    for (int i = had; i < w->to->n && ragged > 1.5f * even; i++) {
        struct pbpara *p = w->to->b[i].p;
        if (p && p->align == PB_JUSTIFY && p->lines < 5) p->align = PB_LEFT, p->right = 0;
    }
}

// ---- the pieces of a column, from top to bottom
// -----------------------------------------------------------------------------
static int by_top(const void *a, const void *b) {
    const struct item *x = *(struct item *const *)a, *y = *(struct item *const *)b;
    return cmp_float(&x->y0, &y->y0);
}
static int by_way(
    const void *a, const void *b) {  // text that runs in other directions, in the order in which it is read
    const struct piece *x = *(struct piece *const *)a, *y = *(struct piece *const *)b;
    if (x->turn != y->turn) return x->turn - y->turn;
    float p = x->turn == 1 ? -x->x0
        : x->turn == 3     ? x->x0
                           : -x->y0,
          q = y->turn == 1 ? -y->x0
        : y->turn == 3     ? y->x0
                           : -y->y0;
    if (fabsf(p - q) > .5f * x->size) return p < q ? -1 : 1;
    p = x->turn == 1   ? x->y0
        : x->turn == 3 ? -x->y0
                       : -x->x0,
    q = y->turn == 1   ? y->y0
        : y->turn == 3 ? -y->y0
                       : -y->x0;
    return cmp_float(&p, &q);
}

static void turned_text(struct work *w, struct piece **v, int n) {
    qsort(v, n, sizeof(*v), by_way);
    for (int i = 0, j; i < n; i = j) {
        struct tline *l = mem_get(&w->mem, (n + 1) * sizeof(*l));
        int k = 0;
        for (j = i; j < n; j++) {
            if (j > i) {
                const struct piece *a = v[j - 1], *b = v[j];
                float away = a->turn & 1 ? fabsf(a->x0 - b->x0) : fabsf(a->y0 - b->y0);
                bool beside = a->turn & 1 ? MIN(a->y1, b->y1) > MAX(a->y0, b->y0) - 2 * a->size
                                          : MIN(a->x1, b->x1) > MAX(a->x0, b->x0) - 2 * a->size;
                if (a->turn != b->turn || a->slant || b->slant || fabsf(a->size - b->size) > .1f * a->size ||
                    away > 1.5f * a->size || !beside)
                    break;
            }
            struct piece **p = mem_get(&w->mem, sizeof(*p));
            *p = v[j];
            l[k] = (struct tline){ .p = p,
                .n = 1,
                .a = v[j]->a,
                .x0 = v[j]->x0,
                .y0 = v[j]->y0,
                .x1 = v[j]->x1,
                .y1 = v[j]->y1,
                .size = v[j]->size,
                .text = v[j]->x0,
                .bold = v[j]->bold,
                .letters = v[j]->letters };
            l[k].base = w->t->c[v[j]->a].y;
            line_end(w, &l[k++]);
        }
        struct pbpara *p = para_of(w, l, k, 0, k, l->x0, l->x1, PB_LEFT);
        p->left = p->first = p->lead = 0, p->turn = v[i]->turn;
        block_add(w->to,
            (struct pblock){
                .kind = PB_PARA, .flow = ++w->flow, .x0 = p->x0, .y0 = p->y0, .x1 = p->x1, .y1 = p->y1, .p = p });
    }
}

static void leaf(struct work *w, struct item **it, int n, float x0, float x1) {
    if (n < 1) return;
    struct piece **v = mem_get(&w->mem, (n + 1) * sizeof(*v)), **t = mem_get(&w->mem, (n + 1) * sizeof(*t));
    struct item **b = mem_get(&w->mem, (n + 1) * sizeof(*b));
    int nv = 0, nt = 0, nb = 0, k = 0, i = 0;
    for (int q = 0; q < n; q++) {
        if (it[q]->b) b[nb++] = it[q];
        else if (it[q]->p->turn || it[q]->p->slant) t[nt++] = it[q]->p;
        else v[nv++] = it[q]->p;
    }
    qsort(b, nb, sizeof(*b), by_top);
    struct tline *l = nv ? lines_of(w, v, nv, &k) : NULL;
    for (int q = 0; q <= nb; q++) {  // text between the blocks
        int from = i;
        while (i < k && (q == nb || (l[i].y0 + l[i].y1) / 2 < (b[q]->y0 + MIN(b[q]->y1, b[q]->y0 + 8)) / 2)) i++;
        if (i > from) paragraphs(w, l + from, i - from, x0, x1);
        if (q < nb) b[q]->b->flow = ++w->flow, b[q]->b->cx0 = x0, b[q]->b->cx1 = x1, block_add(w->to, *b[q]->b);
    }
    if (nt) turned_text(w, t, nt);
}

// ---- the order in which a page is read
// --------------------------------------------------------------------------------------
static void region(struct work *w, struct item **it, int n, float x0, float x1, int deep) {
    struct gap g = { 0 };
    if (n < 1) return;
    if (n < 2 || n > 3000 || deep > 30 || !best_gap(w, it, n, &g)) {
        leaf(w, it, n, x0, x1);
        return;
    }
    struct item **v = mem_get(&w->mem, n * sizeof(*v)), **m = mem_get(&w->mem, n * sizeof(*m));
    int up = 0, k = 0, low = 0;
    float top = 1e9f, bot = -1e9f, a = 1e9f, z = -1e9f;
    for (int i = 0; i < n; i++) {
        float mid = (it[i]->y0 + it[i]->y1) / 2;
        if (mid < g.top) v[up++] = it[i];
        else if (mid <= g.bot)
            m[k++] = it[i], top = MIN(top, it[i]->y0), bot = MAX(bot, it[i]->y1), a = MIN(a, it[i]->x0),
            z = MAX(z, it[i]->x1);
    }
    // level lines among the rows of what may be a table
    float *rule = mem_get(&w->mem, (w->nm + 1) * sizeof(float));
    int nr = 0;
    for (int i = 0; i < w->nm; i++) {
        const struct mark *q = &w->m[i];
        if (q->kind == MK_LEVEL && !q->used && !q->dot && q->y0 > top - 8 && q->y0 < bot + 8 &&
            MIN(q->x1, z) - MAX(q->x0, a) > .1f * (z - a))
            rule[nr++] = q->y0;
    }
    qsort(rule, nr, sizeof(*rule), cmp_float);
    int o = 0;
    for (int i = 0; i < nr; i++)
        if (!o || rule[i] - rule[o - 1] > 2.5f) rule[o++] = rule[i];
    nr = o;
    struct pblock t;
    int how = AS_COLUMNS, from = 0, to = k;
    bool words = true, sure = (w->what & PBW_TABLES) != 0;
    for (int i = 0; i < k; i++) words &= m[i]->p && !m[i]->p->turn && !m[i]->p->slant;
    if (!words || !core(w, m, k, v, up, rule, nr, &from, &to) ||
        text_table(w, m + from, to - from, rule, nr, sure, NULL) != AS_TABLE)
        from = 0, to = k;
    for (int i = 0; i < from; i++) v[up++] = m[i];
    region(w, v, up, x0, x1, deep + 1);
    if (from || to < k) {
        top = 1e9f, bot = -1e9f, a = 1e9f, z = -1e9f;
        for (int i = from; i < to; i++)
            top = MIN(top, m[i]->y0), bot = MAX(bot, m[i]->y1), a = MIN(a, m[i]->x0), z = MAX(z, m[i]->x1);
    }
    if (words) how = text_table(w, m + from, to - from, rule, nr, sure, &t);
    if (how == AS_TABLE) {
        for (int i = 0; i < w->nm; i++) {
            struct mark *q = &w->m[i];
            if (q->kind <= MK_PLUMB && q->y0 > top - 8 && q->y1 < bot + 8 && q->x0 > a - 12 && q->x1 < z + 12)
                q->used = true;
        }
        t.cx0 = x0, t.cx1 = x1;
        block_add(w->to, t);
    } else if (how == AS_LINES || from || to < k) leaf(w, m + from, to - from, x0, x1);
    else {
        int left = 0, right = 0;
        struct item **r = mem_get(&w->mem, k * sizeof(*r));
        for (int i = 0; i < k; i++) {
            if ((m[i]->x0 + m[i]->x1) / 2 < (g.a + g.b) / 2) v[left++] = m[i];
            else r[right++] = m[i];
        }
        if (!left || !right) leaf(w, m, k, x0, x1);
        else region(w, v, left, x0, g.a, deep + 1), region(w, r, right, g.b, x1, deep + 1);
    }
    for (int i = to; i < k; i++) v[low++] = m[i];
    for (int i = 0; i < n; i++)
        if ((it[i]->y0 + it[i]->y1) / 2 > g.bot) v[low++] = it[i];
    region(w, v, low, x0, x1, deep + 1);
}

// ---- what lines and colours mean for letters
// ----------------------------------------------------------------------------------
static int by_left(const void *a, const void *b) {
    const struct item *x = *(struct item *const *)a, *y = *(struct item *const *)b;
    return x->x0 < y->x0 ? -1 : x->x0 > y->x0;
}

static void shift(struct pblock *b, int n, float dx) {
    for (int i = 0; i < n; i++) {
        b[i].x0 += dx, b[i].x1 += dx, b[i].cx0 += dx, b[i].cx1 += dx;
        if (b[i].p) b[i].p->x0 += dx, b[i].p->x1 += dx, b[i].p->text += dx;
        if (!b[i].t) continue;
        for (int c = 0; c <= b[i].t->cols; c++) b[i].t->x[c] += dx;
        for (int c = 0; c < b[i].t->nc; c++) shift(b[i].t->c[c].b, b[i].t->c[c].nb, dx);
    }
}

static bool spread(
    struct work *w, struct item **it, int n) {  // two pages next to each other on a sheet: the left one comes first
    if (w->w < 1.15f * w->h || n < 8) return false;
    struct item **v = mem_get(&w->mem, n * sizeof(*v));
    memcpy(v, it, n * sizeof(*v));
    qsort(v, n, sizeof(*v), by_left);
    float end = v[0]->x1, room = 0, l0 = 1e9f, l1 = 0, r0 = 1e9f, r1 = 0;
    int at = 0;
    for (int i = 1; i < n; i++) {
        float g = v[i]->x0 - end, mid = (v[i]->x0 + end) / 2;
        if (g > MAX(18, room) && mid > .4f * w->w && mid < .6f * w->w) room = g, at = i;
        end = MAX(end, v[i]->x1);
    }
    if (!at) return false;
    int left = 0, right = 0, same = 0;
    for (int i = 0; i < at; i++) {
        if (!v[i]->p) left += (v[i]->y1 - v[i]->y0) / (1.6f * w->body);  // a table or picture
        if (!v[i]->p || v[i]->p->turn) continue;
        left++;
        for (int k = at; k < n; k++)
            if (v[k]->p && !v[k]->p->turn && fabsf(v[k]->p->base - v[i]->p->base) < 1) {
                same++;
                break;
            }
    }
    for (int k = at; k < n; k++) right += v[k]->p ? 1 : (int)((v[k]->y1 - v[k]->y0) / (1.6f * w->body));
    if (left < 3 || right < 3 || same > .7f * left) return false;  // the rows of one table
    for (int i = 0; i < n; i++)
        if (i < at) l0 = MIN(l0, v[i]->x0), l1 = MAX(l1, v[i]->x1);
        else r0 = MIN(r0, v[i]->x0), r1 = MAX(r1, v[i]->x1);
    int k = 0;
    struct item **o = mem_get(&w->mem, n * sizeof(*o));
    for (int half = 0; half < 2; half++) {  // in the order in which they came
        k = 0;
        for (int i = 0; i < n; i++) {
            bool in = false;
            for (int q = half ? at : 0; q < (half ? n : at) && !in; q++) in = v[q] == it[i];
            if (in) o[k++] = it[i];
        }
        int from = w->to->n;
        region(w, o, k, half ? r0 : l0, half ? r1 : l1, 0);
        if (half && w->bk && w->bk->spread && from && !(w->what & PBW_SLIDE))
            w->o->half = from, w->o->w = w->w / 2, shift(w->to->b + from, w->to->n - from, -w->w / 2);
    }
    return true;
}

static void underlines(struct work *w) {
    const struct pch *c = w->t->c;
    for (int i = 0; i < w->nm; i++) {
        struct mark *m = &w->m[i];
        float len = m->x1 - m->x0;
        if (m->used || m->dot) continue;
        if (m->kind == MK_BOX) {  // as high as a line of text: marked
            float high = m->y1 - m->y0;
            if (white(m->rgb) || high > 60) continue;
            for (int k = 0; k < w->np; k++) {
                struct piece *p = w->p[k];
                if (p->gone || p->turn || p->slant || high > 1.75f * p->size || high < .6f * p->size) continue;
                if (m->y0 > p->base - .55f * p->size || m->y1 < p->base - .05f * p->size || m->x0 > p->x1 ||
                    m->x1 < p->x0)
                    continue;
                if (m->x0 < p->x0 - .4f * p->size || m->x1 > p->x1 + .4f * p->size)
                    continue;  // a bar with a text on it
                for (int a = p->a; a < p->a + p->n; a++) {
                    float mid = c[a].x + c[a].w / 2;
                    if (mid > m->x0 && mid < m->x1) w->k[a].hi = m->rgb ? m->rgb : 0x000001, m->used = true;
                }
            }
            continue;
        }
        if (m->kind != MK_LEVEL || len < 2) continue;
        bool table = false;  // it meets an upright line
        for (int k = 0; k < w->nm && !table; k++) {
            const struct mark *q = &w->m[k];
            table = q->kind == MK_PLUMB && q->y1 - q->y0 > 4 && q->x0 > m->x0 - 2 && q->x0 < m->x1 + 2 &&
                q->y0 < m->y0 + 2 && q->y1 > m->y0 - 2;
        }
        if (table) continue;
        float have = 0, size = 0;
        for (int way = 0; way < 2; way++)
            for (int k = 0; k < w->np; k++) {
                struct piece *p = w->p[k];
                if (p->turn || p->slant || m->x0 > p->x1 || m->x1 < p->x0) continue;
                float d = (m->y0 - p->base) / p->size;
                if (d < -.52f || d > .36f || (d > -.18f && d < -.02f) || m->w > .22f * p->size) continue;
                if (!way) {
                    have += MIN(m->x1, p->x1) - MAX(m->x0, p->x0), size = MAX(size, p->size);
                    continue;
                }
                if (len - have > MAX(1.1f * size, 3)) continue;  // longer than the words: a line of its own
                m->used = true;
                for (int a = p->a; a < p->a + p->n; a++) {
                    float mid = c[a].x + c[a].w / 2;
                    if (mid > m->x0 - .5f && mid < m->x1 + .5f) w->k[a].fl |= d < 0 ? PB_STRIKE : PB_UNDER;
                }
            }
    }
}

static int link_no(struct pbpage *o, const char *s) {
    for (int i = 0; i < o->nlink; i++)
        if (!strcmp(o->link[i], s)) return i + 1;
    if (o->nlink >= 60000 || !(o->link = realloc(o->link, (o->nlink + 1) * sizeof(char *)))) return 0;
    o->link[o->nlink] = strdup(s);
    return ++o->nlink;
}

static void links(struct work *w) {
    struct plink *l;
    int n = pd_links(w->d, w->page, &l);
    for (int i = 0; i < n; i++) {
        char t[24];
        float b[4];
        if (!l[i].url && l[i].to.page < 0) continue;
        if (l[i].url && !strncasecmp(l[i].url, "javascript:", 11)) continue;
        mat_box(w->t->m, l[i].r, b);
        snprintf(t, sizeof(t), "#%d", l[i].to.page + 1);
        int no = 0;
        for (int k = 0; k < w->t->n; k++) {
            const struct pch *c = &w->t->c[k];
            float x = c->x + c->w / 2, y = c->y - c->size * .3f;
            if (x < b[0] || x > b[2] || y < b[1] || y > b[3] || c->u < 32) continue;
            if (!no) no = link_no(w->o, l[i].url ? l[i].url : t);
            w->k[k].link = no;
        }
    }
    pd_links_free(l, n);
}

// ---- pictures and drawings
// ------------------------------------------------------------------------------------------------------
struct part {
    float b[4];
    int pics, inks, boxes, only, letters, pieces;
    bool drop;
};

static struct part *parts_of(struct work *w, int *count) {  // what is painted close to each other belongs together
    enum { S = 5 };
    int W = MIN((int)(w->w / S) + 2, 1200), H = MIN((int)(w->h / S) + 2, 1200), n = 0;
    int *g = calloc((size_t)W * H, sizeof(int)), *stack = malloc((size_t)W * H * sizeof(int));
    struct part *p = NULL;
    if (!g || !stack) abort();
#define CELLS(m)                                                                              \
    int cx0 = CLAMP((int)((m)->x0 / S), 0, W - 1), cx1 = CLAMP((int)((m)->x1 / S), 0, W - 1), \
        cy0 = CLAMP((int)((m)->y0 / S), 0, H - 1), cy1 = CLAMP((int)((m)->y1 / S), 0, H - 1)
    for (int i = 0; i < w->nm; i++) {
        struct mark *m = &w->m[i];
        float lx = m->x1 - m->x0, ly = m->y1 - m->y0;
        if (m->used || (m->kind != MK_INK && m->kind != MK_PIC && m->kind != MK_BOX)) continue;
        if (lx * ly > .75f * w->w * w->h && m->kind != MK_PIC) continue;  // the background
        if (m->kind == MK_BOX) {
            if (white(m->rgb)) continue;
            bool text = false;
            for (int k = 0; k < w->np && !text; k++) {
                const struct piece *q = w->p[k];
                text = (q->x0 + q->x1) / 2 > m->x0 && (q->x0 + q->x1) / 2 < m->x1 && (q->y0 + q->y1) / 2 > m->y0 &&
                    (q->y0 + q->y1) / 2 < m->y1;
            }
            if (text) continue;
        }
        CELLS(m);
        for (int y = cy0; y <= cy1; y++)
            for (int x = cx0; x <= cx1; x++) g[y * W + x] = -1;
    }
    for (int i = 0; i < W * H; i++) {
        if (g[i] != -1) continue;
        int top = 0;
        n++;
        stack[top++] = i, g[i] = n;
        while (top) {
            int q = stack[--top], x = q % W, y = q / W;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int a = x + dx, b = y + dy;
                    if (a < 0 || b < 0 || a >= W || b >= H || g[b * W + a] != -1) continue;
                    g[b * W + a] = n, stack[top++] = b * W + a;
                }
        }
    }
    if (n && !(p = calloc(n + 1, sizeof(*p)))) abort();
    for (int i = 0; i < n; i++) p[i] = (struct part){ .b = { 1e9f, 1e9f, -1e9f, -1e9f }, .only = -1 };
    for (int way = 0; way < 2; way++)
        for (int i = 0; i < w->nm; i++) {
            struct mark *m = &w->m[i];
            bool strong = m->kind == MK_INK || m->kind == MK_PIC || m->kind == MK_BOX;
            if (m->used || (m->x1 - m->x0) * (m->y1 - m->y0) > .75f * w->w * w->h * (m->kind == MK_PIC ? 100 : 1) ||
                strong != !way)
                continue;
            int id = 0;
            if (strong) {
                CELLS(m);
                (void)cx1, (void)cy1;
                id = g[cy0 * W + cx0];
                if (id < 1 || (m->kind == MK_BOX && white(m->rgb))) continue;
            } else {  // thin lines and dots belong to what they touch
                for (int k = 0; k < n && !id; k++)
                    if (m->x1 >= p[k].b[0] - 4 && m->x0 <= p[k].b[2] + 4 && m->y1 >= p[k].b[1] - 4 &&
                        m->y0 <= p[k].b[3] + 4)
                        id = k + 1;
                if (!id) continue;
                m->used = true;
            }
            struct part *q = &p[id - 1];
            q->b[0] = MIN(q->b[0], m->x0), q->b[1] = MIN(q->b[1], m->y0), q->b[2] = MAX(q->b[2], m->x1),
            q->b[3] = MAX(q->b[3], m->y1);
            q->pics += m->kind == MK_PIC, q->boxes += m->kind == MK_BOX,
                q->inks += m->kind != MK_PIC && m->kind != MK_BOX;
            if (m->kind == MK_PIC) q->only = i;
        }
#undef CELLS
    for (bool again = true; again;) {  // boxes that lie over each other become one
        again = false;
        for (int i = 0; i < n; i++)
            for (int k = i + 1; k < n && !p[i].drop; k++) {
                struct part *a = &p[i], *b = &p[k];
                if (b->drop || a->b[0] > b->b[2] + 1 || b->b[0] > a->b[2] + 1 || a->b[1] > b->b[3] + 1 ||
                    b->b[1] > a->b[3] + 1)
                    continue;
                for (int q = 0; q < 2; q++)
                    a->b[q] = MIN(a->b[q], b->b[q]), a->b[q + 2] = MAX(a->b[q + 2], b->b[q + 2]);
                a->pics += b->pics, a->inks += b->inks, a->boxes += b->boxes, b->drop = again = true;
                if (b->only >= 0) a->only = b->only;
            }
    }
    free(g), free(stack);
    *count = n;
    return p;
}

static void labels(struct work *w, float *b) {  // names and numbers along the edges of a drawing belong to it
    bool grown[4] = { 0 };
    for (int round = 0; round < 3; round++) {
        float to[4] = { b[0], b[1], b[2], b[3] };
        for (int side = 0; side < 4; side++) {
            int n = 0;
            bool turned = false;
            for (int k = 0; k < w->np; k++) {
                const struct piece *t = w->p[k];
                if (t->gone || t->letters > (t->turn ? 40 : 16) || !t->letters) continue;
                float z = t->size, x = (t->x0 + t->x1) / 2, y = (t->y0 + t->y1) / 2,
                      far = side == 0 ? b[0] - t->x1
                    : side == 1       ? b[1] - t->y1
                    : side == 2       ? t->x0 - b[2]
                                      : t->y0 - b[3];
                if (far < -.7f * z || far > 1.3f * z ||
                    (side & 1 ? x < b[0] - z || x > b[2] + z : y < b[1] - z || y > b[3] + z))
                    continue;
                if (x > b[0] && x < b[2] && y > b[1] && y < b[3]) continue;
                n++, turned |= t->turn != 0;
                if (side == 0) to[0] = MIN(to[0], t->x0);
                if (side == 1) to[1] = MIN(to[1], t->y0);
                if (side == 2) to[2] = MAX(to[2], t->x1);
                if (side == 3) to[3] = MAX(to[3], t->y1);
            }
            if (n < 2 && !turned) to[side] = b[side];
            grown[side] |= to[side] != b[side];
        }
        if (!memcmp(to, b, sizeof(to))) break;
        memcpy(b, to, sizeof(to));
    }
    (void)grown;
}

static void drawings(struct work *w, struct blist *found) {
    int n = 0;
    struct part *p = parts_of(w, &n);
    for (int i = 0; i < n; i++) {
        struct part *q = &p[i];
        float *b = q->b, lx, ly;
        if (q->drop || b[0] > b[2]) continue;
        b[0] = MAX(b[0], 0), b[1] = MAX(b[1], 0), b[2] = MIN(b[2], w->w), b[3] = MIN(b[3], w->h);
        lx = b[2] - b[0], ly = b[3] - b[1];
        if (lx < 3 || ly < 3 || (MAX(lx, ly) < 12 && !q->pics)) continue;
        if (q->inks + q->boxes > 2 && lx > 40 && ly > 40 && lx * ly < .5f * w->w * w->h)
            labels(w, b), lx = b[2] - b[0], ly = b[3] - b[1];
        int prose_ = 0;
        for (int k = 0; k < w->np; k++) {
            const struct piece *t = w->p[k];
            float x = (t->x0 + t->x1) / 2, y = (t->y0 + t->y1) / 2;
            if (t->gone || x < b[0] - 2 || x > b[2] + 2 || y < b[1] - 2 || y > b[3] + 2) continue;
            q->letters += t->letters, q->pieces++, prose_ += t->letters > 34 ? t->letters : 0;
        }
        // text that runs over it: a background or a sign across the page
        bool under = prose_ > 260 || (lx * ly > .7f * w->w * w->h && q->letters > 60);
        if (under) continue;
        bool single = q->pics == 1 && !q->inks && !q->boxes && !q->letters;
        struct pbpic *g = NULL;
        float box[4] = { b[0], b[1], b[2], b[3] };
        if (w->what & PBW_PICTURES) {
            if (single) g = picture_of(w, &w->m[q->only]);
            else {
                float was = w->pic;
                if (q->only >= 0) {  // as sharp as the picture in it
                    const struct mark *m = &w->m[q->only];
                    int pw = 0, ph = 0;
                    if (m->num) pic_size(w->d, pd_load(w->d, m->num), &pw, &ph);
                    if (pw > 0) w->pic = clampf(pw / MAX(m->x1 - m->x0, 1), was, 300 / 72.f);
                }
                box[0] = MAX(0, b[0] - 1), box[1] = MAX(0, b[1] - 1), box[2] = MIN(w->w, b[2] + 1),
                box[3] = MIN(w->h, b[3] + 1);
                g = drawing_of(w, box, q->letters ? 0 : PR_NOTEXT);
                w->pic = was;
            }
            if (!g) continue;
        }
        for (int k = 0; k < w->np && q->letters; k++) {  // its labels are in the picture
            struct piece *t = w->p[k];
            float x = (t->x0 + t->x1) / 2, y = (t->y0 + t->y1) / 2;
            if (x >= b[0] - 2 && x <= b[2] + 2 && y >= b[1] - 2 && y <= b[3] + 2 && w->what & PBW_PICTURES)
                t->gone = true;
        }
        if (g)
            block_add(found,
                (struct pblock){
                    .kind = PB_PICTURE, .x0 = box[0], .y0 = box[1], .x1 = box[2], .y1 = box[3], .pic = g });
    }
    free(p);
}

static bool into_cell(struct blist *l, int n, const struct pblock *k) {  // a picture in a table
    float x = (k->x0 + k->x1) / 2, y = (k->y0 + k->y1) / 2;
    for (int i = 0; i < n; i++) {
        struct pbtable *t = l->b[i].t;
        if (!t || x < l->b[i].x0 || x > l->b[i].x1 || y < l->b[i].y0 || y > l->b[i].y1) continue;
        for (int c = 0; c < t->nc; c++) {
            struct pbcell *q = &t->c[c];
            if (x < t->x[q->col] || x > t->x[MIN(q->col + q->span, t->cols)] || y < t->y[q->row] ||
                y > t->y[MIN(q->row + q->down, t->rows)])
                continue;
            if (!(q->b = realloc(q->b, (q->nb + 1) * sizeof(*q->b)))) abort();
            int at = 0;
            while (at < q->nb && q->b[at].y0 < k->y0) at++;
            memmove(q->b + at + 1, q->b + at, (q->nb - at) * sizeof(*q->b));
            q->b[at] = *k, q->nb++;
            return true;
        }
    }
    return false;
}

static void rules(struct work *w, struct blist *l) {  // lines across the page that belong to nothing else
    for (int i = 0; i < w->nm; i++) {
        struct mark *m = &w->m[i];
        float len = m->x1 - m->x0;
        if (m->kind != MK_LEVEL || m->used || m->dot || m->frame || len < 60) continue;
        int at = -1, first = -1;
        bool twice = false;
        for (int k = 0; k < l->n; k++) {
            const struct pblock *b = &l->b[k];
            if (MIN(b->x1, m->x1) - MAX(b->x0, m->x0) < 4) continue;
            if (b->kind == PB_RULE && fabsf(b->y0 - m->y0) < 4) twice = true;
            if ((b->y0 + b->y1) / 2 < m->y0) {
                if (at < 0 || b->y1 > l->b[at].y1) at = k;
            } else if (first < 0) first = k;
        }
        if (twice || (at < 0 && first < 0)) continue;
        // only when it lies between things that are as wide
        at = at < 0 ? first : at + 1;
        struct pblock r = { .kind = PB_RULE,
            .flow = ++w->flow,
            .x0 = m->x0,
            .y0 = m->y0 - m->w / 2,
            .x1 = m->x1,
            .y1 = m->y0 + m->w / 2,
            .rgb = m->rgb,
            .w = m->w };
        block_add(l, r);
        memmove(l->b + at + 1, l->b + at, (l->n - 1 - at) * sizeof(*l->b));
        l->b[at] = r;
        m->used = true;
    }
}

// ---- slides: everything that is painted, one by one
// ------------------------------------------------------------------------------
struct thing {
    struct pbshape s;
    u64 key;  // of the path and its colours
    float m[6];
    int num;
    bool hard, pic, gone;  // hard: more than lines and colours, has to be painted
};

static u64 path_key(const struct prshape *s) {
    u64 h = 1469598103934665603ull;
#define MIX(v) (h = (h ^ (v)) * 1099511628211ull)
    MIX(s->rgb), MIX(s->srgb), MIX((u64)s->fill | s->stroke << 1 | s->eo << 2);
    for (int i = 0; s->p && i < s->p->n; i++) MIX(s->p->op[i]);
    for (int i = 0; s->p && i < s->p->nv; i++) {
        u32 b;
        memcpy(&b, &s->p->v[i], 4);
        MIX(b);
    }
#undef MIX
    return h;
}

static struct thing *thing_add(struct work *w) {
    if (w->nth >= 20000) return w->many = true, NULL;
    if (w->nth == w->cth && !(w->th = realloc(w->th, (w->cth = w->cth * 2 + 64) * sizeof(*w->th)))) abort();
    struct thing *t = &w->th[w->nth++];
    *t = (struct thing){ .s.at = w->count };
    return t;
}

static void thing_drop(struct thing *t) {
    free(t->s.op), free(t->s.xy), t->s.op = NULL, t->s.xy = NULL, t->s.n = t->s.nxy = 0;
}

static void path_op(struct pbshape *s, char op, const float *v) {
    int k = op == 'C' ? 6 : op == 'Z' ? 0 : 2;
    if (!(s->op = realloc(s->op, s->n + 1)) || !(s->xy = realloc(s->xy, (s->nxy + k + 1) * sizeof(float)))) abort();
    s->op[s->n++] = op;
    if (k) memcpy(s->xy + s->nxy, v, k * sizeof(float));
    s->nxy += k;
}

static bool line_cut(const float *b, float *p) {  // the part of a line that lies in a box
    float t0 = 0, t1 = 1, d[2] = { p[2] - p[0], p[3] - p[1] };
    for (int i = 0; i < 4; i++) {
        float q = i & 1 ? 1 : -1, e = q * d[i / 2], r = q * (b[(i & 1) * 2 + i / 2] - p[i / 2]);
        if (fabsf(e) < 1e-6f) {
            if (r < 0) return false;
        } else if (e < 0) t0 = MAX(t0, r / e);
        else t1 = MIN(t1, r / e);
    }
    if (t0 >= t1) return false;
    float x = p[0], y = p[1];
    p[0] = x + d[0] * t0, p[1] = y + d[1] * t0, p[2] = x + d[0] * t1, p[3] = y + d[1] * t1;
    return true;
}

static bool cut_lines(struct pbshape *s, const float *b) {  // lines without curves, cut off at the edges of a box
    struct pbshape o = *s;
    float at[2] = { 0 }, from[2] = { 0 }, end[2] = { 1e9f, 1e9f };
    const float *v = s->xy;
    for (int i = 0; i < s->n; i++)
        if (s->op[i] == 'C') return false;
    o.op = NULL, o.xy = NULL, o.n = o.nxy = 0;
    for (int i = 0; i < s->n; i++) {
        float p[4] = { at[0], at[1], from[0], from[1] };
        if (s->op[i] != 'Z') memcpy(p + 2, v, 2 * sizeof(float)), memcpy(at, v, sizeof(at)), v += 2;
        else memcpy(at, from, sizeof(at));
        if (s->op[i] == 'M') {
            memcpy(from, at, sizeof(from)), end[0] = 1e9f;
            continue;
        }
        if (!line_cut(b, p)) continue;
        if (fabsf(p[0] - end[0]) > .01f || fabsf(p[1] - end[1]) > .01f) path_op(&o, 'M', p);
        path_op(&o, 'L', p + 2);
        end[0] = p[2], end[1] = p[3];
    }
    free(s->op), free(s->xy);
    *s = o;
    return true;
}

static bool cut_area(struct pbshape *s, const float *b) {  // one area without curves
    int n = 0;
    float *p = malloc((s->n * 4 + 16) * 2 * sizeof(float)), *q = malloc((s->n * 4 + 16) * 2 * sizeof(float));
    if (!p || !q) abort();
    for (int i = 0; i < s->n; i++)
        if (s->op[i] == 'C' || (i && s->op[i] == 'M') || s->n > 1000) {
            free(p), free(q);
            return false;
        }
    n = s->nxy / 2;
    memcpy(p, s->xy, s->nxy * sizeof(float));
    for (int e = 0; e < 4 && n; e++) {
        int k = 0, a = e & 1;
        float at = b[e], way = e < 2 ? 1 : -1;
        for (int i = 0; i < n; i++) {
            const float *c = p + 2 * i, *d = p + 2 * ((i + 1) % n);
            bool in = (c[a] - at) * way >= 0, next = (d[a] - at) * way >= 0;
            if (in) q[2 * k] = c[0], q[2 * k + 1] = c[1], k++;
            if (in != next) {
                float t = (at - c[a]) / (d[a] - c[a]);
                q[2 * k] = c[0] + (d[0] - c[0]) * t, q[2 * k + 1] = c[1] + (d[1] - c[1]) * t, k++;
            }
            if (k > s->n * 4 + 12) break;
        }
        float *t = p;
        p = q, q = t, n = k;
    }
    s->n = s->nxy = 0;
    for (int i = 0; i < n; i++) path_op(s, i ? 'L' : 'M', p + 2 * i);
    if (n) path_op(s, 'Z', NULL);
    free(p), free(q);
    return true;
}

static void path_bounds(struct pbshape *s) {
    float *b = s->b, x = 0, y = 0;
    const float *v = s->xy;
    b[0] = b[1] = 1e9f, b[2] = b[3] = -1e9f;
#define SEE(X, Y) b[0] = MIN(b[0], X), b[1] = MIN(b[1], Y), b[2] = MAX(b[2], X), b[3] = MAX(b[3], Y)
    for (int i = 0; i < s->n; i++) {
        if (s->op[i] == 'Z') continue;
        if (s->op[i] == 'C') {
            for (int k = 1; k < 8; k++) {
                float t = k / 8.f, r = 1 - t, c0 = r * r * r, c1 = 3 * r * r * t, c2 = 3 * r * t * t, c3 = t * t * t;
                float px = c0 * x + c1 * v[0] + c2 * v[2] + c3 * v[4], py = c0 * y + c1 * v[1] + c2 * v[3] + c3 * v[5];
                SEE(px, py);
            }
            v += 4;
        }
        x = v[0], y = v[1], v += 2;
        SEE(x, y);
    }
#undef SEE
}

static void keep_shape(struct work *w, const struct prshape *s) {
    bool fill = s->fill && s->fa >= .03f, stroke = s->stroke && s->sa >= .03f;
    if (s->p && !fill && !stroke) return;
    struct thing *t = thing_add(w);
    if (!t) return;
    t->s.fill = fill, t->s.stroke = stroke, t->s.eo = s->eo, t->s.rgb = s->rgb, t->s.srgb = s->srgb, t->s.fa = s->fa,
    t->s.sa = s->sa;
    t->key = path_key(s), t->hard = s->hard || s->odd || !s->p;
    memcpy(t->m, s->m, sizeof(t->m)), memcpy(t->s.b, s->box, sizeof(t->s.b));
    if (!t->hard && s->p->n > 4000) t->hard = true;
    if (t->hard) return;
    t->s.w = stroke && s->pen ? MAX(s->pen->w * mat_scale(s->m), .25f) : 0;
    if (stroke && s->pen && s->pen->nd > 0) t->s.dash = s->pen->dash[0] <= 1.6f * s->pen->w ? 2 : 1;
    const float *v = s->p->v;
    float x = 0, y = 0, p[6];
    for (int i = 0; i < s->p->n; i++) {
        int op = s->p->op[i], n = op == P_C ? 3 : op == P_Q ? 2 : op == P_Z ? 0 : 1;
        for (int k = 0; k < n; k++, v += 2) mat_pt(s->m, v[0], v[1], &p[2 * k], &p[2 * k + 1]);
        for (int k = 0; k < 2 * n; k++) p[k] = clampf(p[k], -20000, 20000);
        if (op == P_Q) {
            float c[6] = { x + (p[0] - x) * 2 / 3, y + (p[1] - y) * 2 / 3, p[2] + (p[0] - p[2]) * 2 / 3,
                p[3] + (p[1] - p[3]) * 2 / 3, p[2], p[3] };
            memcpy(p, c, sizeof(c)), n = 3;
        }
        path_op(&t->s, op == P_Z ? 'Z' : op == P_M ? 'M' : n == 3 ? 'C' : 'L', p);
        if (n) x = p[2 * n - 2], y = p[2 * n - 1];
    }
    bool cut = s->cut;
    if (cut && fill && stroke) cut = !(t->hard = true);
    if (cut && !(fill ? cut_area(&t->s, s->box) : cut_lines(&t->s, s->box))) t->hard = true;
    if (t->hard) thing_drop(t);
    else if (!t->s.n) t->gone = true, thing_drop(t);
    else path_bounds(&t->s);
}

static void keep_picture(struct work *w, const struct prpic *p) {
    struct thing *t = thing_add(w);
    if (!t) return;
    t->pic = true, t->num = p->num;
    memcpy(t->m, p->m, sizeof(t->m)), memcpy(t->s.b, p->box, sizeof(t->s.b));
}

struct wanted {  // paint only these
    struct thing **v;
    int n;
    float zx, zy;
};
static bool same_place(const struct wanted *q, const float *a, const float *m) {
    for (int i = 0; i < 6; i++)
        if (fabsf(m[i] / (i & 1 ? q->zy : q->zx) - a[i]) > (i < 4 ? .01f * fabsf(a[i]) + .002f : .08f)) return false;
    return true;
}
static bool shape_off(void *arg, const struct prshape *s) {
    const struct wanted *q = arg;
    u64 key = path_key(s);
    for (int i = 0; i < q->n; i++)
        if (!q->v[i]->pic && q->v[i]->key == key && same_place(q, q->v[i]->m, s->m)) return false;
    return true;
}
static bool picture_off(void *arg, const struct prpic *p) {
    const struct wanted *q = arg;
    for (int i = 0; i < q->n; i++)
        if (q->v[i]->pic && q->v[i]->num == p->num && same_place(q, q->v[i]->m, p->m)) return false;
    return true;
}

static struct pbpic *paint_things(struct work *w, struct thing **v, int n,
    float *b) {  // on paper that can be seen through; b: the box around them, gets whole points
    float z = w->pic;
    b[0] = b[1] = 1e9f, b[2] = b[3] = -1e9f;
    for (int i = 0; i < n; i++) {
        const float *q = v[i]->s.b;
        float e = v[i]->pic ? 0 : v[i]->s.w / 2 + .5f;
        b[0] = MIN(b[0], q[0] - e), b[1] = MIN(b[1], q[1] - e), b[2] = MAX(b[2], q[2] + e), b[3] = MAX(b[3], q[3] + e);
        if (!v[i]->pic || !v[i]->num) continue;
        int pw = 0, ph = 0;
        pic_size(w->d, pd_load(w->d, v[i]->num), &pw, &ph);
        if (pw > 0 && q[2] - q[0] > 1) z = clampf(pw / (q[2] - q[0]), z, 300 / 72.f);
    }
    b[0] = MAX(b[0], 0), b[1] = MAX(b[1], 0), b[2] = MIN(b[2], w->w), b[3] = MIN(b[3], w->h);
    float lx = b[2] - b[0], ly = b[3] - b[1];
    if (lx < .5f || ly < .5f) return NULL;
    while (lx * z * ly * z > 4e6f) z *= .9f;
    struct wanted q = { .v = v, .n = n };
    struct prhook h = { .arg = &q, .picture = picture_off, .shape = shape_off };
    struct prjob *j = pr_begin(w->d, w->page, z, w->turn, PR_NOTEXT | PR_CLEAR | PR_NOTES | PR_FEW, &h);
    q.zx = pr_w(j) / w->w, q.zy = pr_h(j) / w->h;
    int x0 = CLAMP((int)floorf(b[0] * q.zx + .02f), 0, pr_w(j)),
        y0 = CLAMP((int)floorf(b[1] * q.zy + .02f), 0, pr_h(j));
    int x1 = CLAMP((int)ceilf(b[2] * q.zx - .02f), 0, pr_w(j)), y1 = CLAMP((int)ceilf(b[3] * q.zy - .02f), 0, pr_h(j));
    struct image *m = x1 > x0 && y1 > y0 ? image_new(x1 - x0, y1 - y0) : NULL;
    int per = CLAMP((1 << 20) / MAX(x1 - x0, 1), 32, 2048);
    if (m) pr_only(j, x0, x1);
    for (int y = y0; m && y < y1; y += per) pr_rows(j, y, MIN(per, y1 - y), m->px + (size_t)(y - y0) * m->w, m->w);
    pr_end(j);
    b[0] = x0 / q.zx, b[1] = y0 / q.zy, b[2] = x1 / q.zx, b[3] = y1 / q.zy;
    return pack(m);
}

static bool touching(const float *a, const float *b, float e) {
    return a[0] < b[2] + e && a[2] > b[0] - e && a[1] < b[3] + e && a[3] > b[1] - e;
}
static bool page_wide(const struct work *w, const float *b) {
    return b[0] < 2 && b[1] < 2 && b[2] > w->w - 2 && b[3] > w->h - 2;
}

static void out_shape(struct pbpage *o, struct pbshape s) {
    if (!(o->nsh & 31) && !(o->sh = realloc(o->sh, (o->nsh + 32) * sizeof(*o->sh)))) abort();
    o->sh[o->nsh++] = s;
}

// what is painted goes to the page: colour of the paper, shapes, pictures
static void things_out(struct work *w, int all) {
    struct pbpage *o = w->o;
    u8 *st = calloc(all + 2, 1);
    struct thing **v = malloc((w->nth + 1) * sizeof(*v));
    if (!st || !v) abort();
    o->paper = 0xFFFFFF;
    for (int i = 0; i < w->nm; i++) {  // lines of tables, signs of lists, lines below words
        const struct mark *m = &w->m[i];
        if (m->at > 0 && m->at <= all) st[m->at] |= 1 | (m->used ? 0 : 2) | (m->used && m->kind == MK_SMALL ? 4 : 0);
    }
    int n = 0;
    for (int i = 0; i < w->nth; i++) {
        struct thing *t = &w->th[i];
        t->gone |= !t->pic && (st[t->s.at] == 1 || st[t->s.at] & 4);
        if (t->gone || t->s.b[2] <= 0 || t->s.b[3] <= 0 || t->s.b[0] >= w->w || t->s.b[1] >= w->h) continue;
        if (!t->hard && !t->pic && t->s.fill && !t->s.stroke && t->s.fa > .98f && t->s.n < 7 && page_wide(w, t->s.b)) {
            o->paper = t->s.rgb;
            for (int k = 0; k < n; k++) v[k]->gone = true;  // nobody sees what is below
            n = 0;
            continue;
        }
        v[n++] = t;
    }
    free(st);
    // many shapes with the same look become one
    int simple = 0, points = 0;
    for (int i = 0; i < n; i++) simple += !v[i]->pic && !v[i]->hard;
    if (simple > 80) {
        enum { PARTS = 400 };
        float (*box)[4] = malloc(PARTS * sizeof(*box));
        struct thing *cur = NULL;
        int np = 0, k = 0;
        if (!box) abort();
        for (int i = 0; i < n; i++) {
            struct thing *t = v[i];
            struct pbshape *a = cur ? &cur->s : NULL, *b = &t->s;
            bool one = a && !t->pic && !t->hard && np < PARTS && a->nxy + b->nxy < 24000 && a->fill == b->fill &&
                a->stroke == b->stroke && (!a->fill || (a->rgb == b->rgb && fabsf(a->fa - b->fa) < .01f)) &&
                (!a->stroke ||
                    (a->srgb == b->srgb && fabsf(a->sa - b->sa) < .01f && fabsf(a->w - b->w) < .1f &&
                        a->dash == b->dash));
            for (int q = 0; q < np && one && (a->fill || a->sa < .99f); q++) one = !touching(box[q], b->b, 0);
            if (!one) {
                v[k++] = t;
                cur = t->pic || t->hard ? NULL : t, np = 0;
                if (cur) memcpy(box[np++], b->b, sizeof(*box));
                continue;
            }
            memcpy(box[np++], b->b, sizeof(*box));
            if (!(a->op = realloc(a->op, a->n + b->n)) ||
                !(a->xy = realloc(a->xy, (a->nxy + b->nxy + 1) * sizeof(float))))
                abort();
            memcpy(a->op + a->n, b->op, b->n), memcpy(a->xy + a->nxy, b->xy, b->nxy * sizeof(float));
            a->n += b->n, a->nxy += b->nxy;
            for (int q = 0; q < 2; q++) a->b[q] = MIN(a->b[q], b->b[q]), a->b[q + 2] = MAX(a->b[q + 2], b->b[q + 2]);
        }
        free(box);
        n = k;
        simple = 0;
        for (int i = 0; i < n; i++) simple += !v[i]->pic && !v[i]->hard;
    }
    for (int i = 0; i < n; i++) points += v[i]->s.nxy / 2;
    // what must be painted: neighbours that touch each other together
    int runs = 0;
    for (int pass = 0; pass < 2; pass++) {
        bool whole = pass && (runs > 24 || simple > 400 || points > 60000 || w->many);
        if (!pass && !(w->what & PBW_PICTURES)) continue;
        for (int i = 0, j; i < n; i = j) {
            struct thing *t = v[i];
            j = i + 1;
            if (whole) j = n;
            else if (!t->hard && !t->pic) {
                if (pass) out_shape(o, t->s), t->s.op = NULL, t->s.xy = NULL;
                continue;
            } else {
                float b[4];
                memcpy(b, t->s.b, sizeof(b));
                for (;
                    j < n && v[j]->hard == t->hard && v[j]->pic == t->pic && touching(b, v[j]->s.b, t->pic ? .8f : 2);
                    j++)
                    for (int q = 0; q < 2; q++)
                        b[q] = MIN(b[q], v[j]->s.b[q]), b[q + 2] = MAX(b[q + 2], v[j]->s.b[q + 2]);
                if (t->pic && j - i < 4) j = i + 1;  // photos that overlap stay separate, slices of one picture do not
            }
            if (!pass) {
                runs += t->hard || j - i > 1;
                continue;
            }
            if (!(w->what & PBW_PICTURES)) continue;
            struct pbshape s = { .at = t->s.at };
            memcpy(s.b, t->s.b, sizeof(s.b));
            if (t->pic && j == i + 1 && !whole) {
                for (int k = 0; k < w->nm && !s.pic; k++)
                    if (w->m[k].kind == MK_PIC && w->m[k].at == t->s.at) s.pic = picture_of(w, &w->m[k]);
            } else s.pic = paint_things(w, v + i, j - i, s.b);
            if (s.pic) out_shape(o, s);
        }
    }
    free(v);
}

// ---- slides: texts are where they are
// ----------------------------------------------------------------------------------------------
static bool shut(const struct pbshape *s) {  // a shape that can have a text in it
    if (s->fill) return true;
    int n = s->n;
    return n > 2 &&
        (s->op[n - 1] == 'Z' ||
            (fabsf(s->xy[0] - s->xy[s->nxy - 2]) < .6f && fabsf(s->xy[1] - s->xy[s->nxy - 1]) < .6f));
}

static int home_of(const struct work *w, const struct piece *p) {  // the smallest shape around it: its number, or 0
    float y = (p->y0 + p->y1) / 2, best = .6f * w->w * w->h;
    int home = 0;
    for (int i = 0; i < w->nth; i++) {
        const struct thing *t = &w->th[i];
        const float *b = t->s.b;
        float lx = b[2] - b[0], ly = b[3] - b[1];
        if (t->pic || t->hard || t->gone || lx * ly >= best || lx < p->size || ly < .9f * p->size) continue;
        if (p->x0 < b[0] - 1.5f || p->x1 > b[2] + 1.5f || y < b[1] || y > b[3] || !shut(&t->s)) continue;
        best = lx * ly, home = t->s.at;
    }
    return home;
}

static bool line_between(const struct work *w, const struct piece *a, const struct piece *b) {
    for (int i = 0; i < w->nm; i++) {
        const struct mark *m = &w->m[i];
        if (m->kind != MK_LEVEL || m->used || m->dot || m->x1 - m->x0 < 20) continue;
        if (m->y0 > a->base + .12f * a->size && m->y0 < b->base - .55f * b->size &&
            MIN(m->x1, MAX(a->x1, b->x1)) - MAX(m->x0, MIN(a->x0, b->x0)) > .5f * MIN(b->x1 - b->x0, m->x1 - m->x0))
            return true;
    }
    return false;
}

struct cloud {  // letters that belong into one box
    float x0, y0, x1, y1;
    int home, n;
    struct item **it;
    struct pblock *b;  // or a table
};

static bool below(const struct piece *a, const struct piece *b) {  // b may be the next line of the box that a is in
    float z = MIN(a->size, b->size), Z = MAX(a->size, b->size), gap = b->y0 - a->y1;
    if (gap > 1.15f * z || gap < -.7f * z || b->base - a->base < .5f * z || (Z > 1.13f * z && gap > .5f * z) ||
        Z > 1.6f * z)
        return false;
    float over = MIN(a->x1, b->x1) - MAX(a->x0, b->x0), least = MIN(a->x1 - a->x0, b->x1 - b->x0);
    if (over <= 0) return false;
    if (fabsf(a->x0 - b->x0) < 1.3f * Z || fabsf(a->x0 + a->x1 - b->x0 - b->x1) < Z || fabsf(a->x1 - b->x1) < .5f * Z)
        return true;
    return fabsf(a->x0 - b->x0) < 5 * Z && over > .5f * least;
}

// Two pieces beside each other: is the room between them the gap between two columns? Then the lines above and below
// leave it free, too, and those on the right start below each other.
static bool gutter(struct piece *const *p, int n, const int *home, int i, int k) {
    const struct piece *a = p[i], *b = p[k];
    if (a->x0 > b->x0) a = p[k], b = p[i];
    float z = MIN(a->size, b->size), g0 = a->x1, g1 = b->x0, y0 = MIN(a->y0, b->y0) - 3.2f * z,
          y1 = MAX(a->y1, b->y1) + 3.2f * z;
    int left = 0, right = 0;
    for (int q = 0; q < n; q++) {
        const struct piece *t = p[q];
        if (q == i || q == k || t->turn || t->slant || home[q] != home[i] || t->y1 < y0 || t->y0 > y1) continue;
        if (t->x0 < g0 - z && t->x1 > g1 + z) return false;  // words go on across it
        if (t->x1 < g1 + .3f * z && t->x0 < g0) g0 = MAX(g0, t->x1), left += t->x1 > g0 - 15 * z;
        else if (t->x0 > g0 - .3f * z && t->x1 > g1) g1 = MIN(g1, t->x0), right += fabsf(t->x0 - b->x0) < .5f * z;
        if (g1 - g0 < .5f * z) return false;
    }
    return left && right > 1;
}

static bool apart(
    struct piece *const *p, int n, const int *home, int i, int k) {  // beside each other, but not one line
    const struct piece *a = p[i], *b = p[k];
    float z = MIN(a->size, b->size), gap = MAX(a->x0, b->x0) - MIN(a->x1, b->x1);
    if ((b->col > 0 && a->x1 < b->col + .1f * z) || (a->col > 0 && b->x1 < a->col + .1f * z)) return true;
    return gap >= 1.35f * z || (gap > .55f * z && gutter(p, n, home, i, k));
}

static int by_line(const void *a, const void *b) {
    const struct piece *x = *(struct piece *const *)a, *y = *(struct piece *const *)b;
    return x->base != y->base ? cmp_float(&x->base, &y->base) : cmp_float(&x->x0, &y->x0);
}

static void in_order_of(struct cloud **v, int n, struct cloud **o, int *k, int deep) {  // rows first, then columns
    if (n < 2) {
        if (n) o[(*k)++] = v[0];
        return;
    }
    struct cloud **t = malloc(n * sizeof(*t));
    if (!t) abort();
    for (int way = 0; way < 2; way++) {
        for (int i = 1; i < n; i++)
            for (int j = i; j > 0 && (way ? v[j]->x0 < v[j - 1]->x0 : v[j]->y0 < v[j - 1]->y0); j--) {
                struct cloud *q = v[j];
                v[j] = v[j - 1], v[j - 1] = q;
            }
        if (deep > 40) break;
        float end = way ? v[0]->x1 : v[0]->y1;
        int from = 0, parts = 0;
        for (int i = 1; i <= n; i++) {
            if (i < n && (way ? v[i]->x0 : v[i]->y0) < end - 1) {
                end = MAX(end, way ? v[i]->x1 : v[i]->y1);
                continue;
            }
            if (i == n && !parts) break;
            memcpy(t, v + from, (i - from) * sizeof(*t));
            in_order_of(t, i - from, o, k, deep + 1);
            parts++, from = i;
            if (i < n) end = way ? v[i]->x1 : v[i]->y1;
        }
        if (parts) {
            free(t);
            return;
        }
    }
    for (int i = 1; i < n; i++)  // neither: as they come, from the top
        for (int j = i; j > 0 && v[j]->y0 < v[j - 1]->y0; j--) {
            struct cloud *q = v[j];
            v[j] = v[j - 1], v[j - 1] = q;
        }
    memcpy(o + *k, v, n * sizeof(*v)), *k += n;
    free(t);
}

static void clouds(struct work *w, struct blist *found) {
    struct piece **p = mem_get(&w->mem, (w->np + 1) * sizeof(*p));
    int n = 0;
    for (int i = 0; i < w->np; i++)
        if (!w->p[i]->gone) p[n++] = w->p[i];
    qsort(p, n, sizeof(*p), by_line);
    int *up = malloc((n + 1) * sizeof(int)), *home = malloc((n + 1) * sizeof(int)), nc = 0;
    struct cloud *c = calloc(n + found->n + 1, sizeof(*c)), **v = malloc((n + found->n + 1) * sizeof(*v)),
                 **o = malloc((n + found->n + 1) * sizeof(*o));
    if (!up || !home || !c || !v || !o) abort();
    float big = 0;
    for (int i = 0; i < n; i++) up[i] = i, home[i] = home_of(w, p[i]), big = MAX(big, p[i]->size);
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n && p[k]->base - p[i]->base < 3 * big; k++) {
            const struct piece *a = p[i], *b = p[k];
            if (home[i] != home[k] || a->turn != b->turn || a->slant || b->slant) continue;
            float Z = MAX(a->size, b->size), z = MIN(a->size, b->size);
            if (a->turn) {  // lines of text that runs up or down
                bool side = a->turn & 1;
                float gap = side ? MAX(a->x0, b->x0) - MIN(a->x1, b->x1) : MAX(a->y0, b->y0) - MIN(a->y1, b->y1),
                      over = side ? MIN(a->y1, b->y1) - MAX(a->y0, b->y0) : MIN(a->x1, b->x1) - MAX(a->x0, b->x0);
                if (gap < .6f * z && over > 0 && Z < 1.13f * z) up[root(up, k)] = root(up, i);
                continue;
            }
            if (b->base - a->base < .45f * Z && MIN(a->y1, b->y1) - MAX(a->y0, b->y0) > .4f * z) {  // beside each other
                if (!apart(p, n, home, i, k)) up[root(up, k)] = root(up, i);
                continue;
            }
            if (!below(a, b)) continue;
            // one line above two columns, or two columns above one line: no box has both
            bool fork = false;
            for (int q = 0; q < n && !fork; q++) {
                const struct piece *t = p[q];
                if (q == i || q == k || t->turn || t->slant || home[q] != home[i]) continue;
                bool low = fabsf(t->base - b->base) < .45f * z && below(a, t) && apart(p, n, home, q, k);
                bool high = fabsf(t->base - a->base) < .45f * z && below(t, b) && apart(p, n, home, q, i);
                fork = low || high;
            }
            if (!fork && !line_between(w, a, b)) up[root(up, k)] = root(up, i);
        }
    for (int i = 0; i < n; i++) up[i] = root(up, i);
    struct item *it = mem_get(&w->mem, (n + 1) * sizeof(*it)), **li = mem_get(&w->mem, (n + 1) * sizeof(*li));
    for (int i = 0, at = 0; i < n; i++) {
        if (up[i] != i) continue;
        struct cloud *q = &c[nc++];
        *q = (struct cloud){ 1e9f, 1e9f, -1e9f, -1e9f, home[i], 0, li + at, NULL };
        for (int k = 0; k < n; k++) {
            if (up[k] != i) continue;
            it[at] = (struct item){ p[k]->x0, p[k]->y0, p[k]->x1, p[k]->y1, p[k], NULL }, q->it[q->n++] = &it[at], at++;
            q->x0 = MIN(q->x0, p[k]->x0), q->y0 = MIN(q->y0, p[k]->y0), q->x1 = MAX(q->x1, p[k]->x1),
            q->y1 = MAX(q->y1, p[k]->y1);
        }
    }
    for (int i = 0; i < found->n; i++)
        c[nc++] =
            (struct cloud){ found->b[i].x0, found->b[i].y0, found->b[i].x1, found->b[i].y1, 0, 0, NULL, &found->b[i] };
    for (int i = 0; i < nc; i++) v[i] = &c[i];
    int k = 0;
    in_order_of(v, nc, o, &k, 0);
    for (int i = 0; i < nc; i++) {
        struct cloud *q = o[i];
        int from = w->to->n;
        if (q->b) {
            q->b->flow = i + 1, q->b->cx0 = q->b->cx1 = 0;
            block_add(w->to, *q->b);
            continue;
        }
        float a = q->x0, z = q->x1;  // where the text could go: shows if it stands in the middle
        for (int t = 0; t < w->nth && q->home; t++)
            if (w->th[t].s.at == q->home) a = MIN(a, w->th[t].s.b[0]), z = MAX(z, w->th[t].s.b[2]);
        if (!q->home && fabsf(a + z - w->w) < .03f * w->w && z - a < .8f * w->w)
            a = MIN(a, .04f * w->w), z = MAX(z, .96f * w->w);
        leaf(w, q->it, q->n, a, z);
        for (int t = from; t < w->to->n; t++) {
            struct pblock *b = &w->to->b[t];
            b->flow = i + 1, b->in = q->home, b->cx0 = a, b->cx1 = z;
        }
    }
    free(up), free(home), free(c), free(v), free(o);
}

// ---- a page
// ---------------------------------------------------------------------------------------------------------------------
static bool unreadable(
    const struct work *w) {  // the file has shapes of letters, but does not say which letters they are
    int good = 0, odd = 0;
    for (int i = 0; i < w->t->n; i++) {
        u32 c = w->t->c[i].u;
        if (c <= 32 || c == 0xA0 || w->t->c[i].flags & PT_HIDDEN) continue;
        if (c < 0x80
                ? isalnum(c) || strchr(".,;:()-'\"/%", c) != NULL
                : (c >= 0xC0 && c < 0x2000) || (c >= 0x2E80 && c < 0xE000) || (c >= 0xF900 && c < 0xFFF0) || c > 0xFFFF)
            good++;
        else if (c != '_') odd++;
    }
    return odd > 80 && odd > good * 1.5f;
}

struct pbline {  // comes again on many pages
    char text[100];
    float y;
    bool foot;
};

static void face_name(const char *raw, char *o, int n) {  // "TimesNewRomanPS-BoldMT" -> "Times New Roman"
    static const struct {
        const char *a, *b;
    } K[] = { { "TimesNewRoman", "Times New Roman" }, { "Times", "Times New Roman" }, { "CourierNew", "Courier New" },
        { "Courier", "Courier New" }, { "Helvetica", "Arial" }, { "NimbusRom", "Times New Roman" },
        { "NimbusSan", "Arial" }, { "NimbusMon", "Courier New" }, { "URWPallad", "Palatino Linotype" },
        { "URWBookman", "Bookman Old Style" }, { "CenturySchL", "Century Schoolbook" }, { "Arial", "Arial" },
        { "SegoeUI", "Segoe UI" }, { "DejaVuSansMono", "DejaVu Sans Mono" }, { "DejaVuSans", "DejaVu Sans" },
        { "DejaVuSerif", "DejaVu Serif" }, { "TrebuchetMS", "Trebuchet MS" }, { "ComicSansMS", "Comic Sans MS" },
        { "GillSansMT", "Gill Sans MT" }, { "PTSans", "PT Sans" }, { "PTSerif", "PT Serif" }, { "IBMPlex", "IBM Plex" },
        { "BookAntiqua", "Book Antiqua" }, { "MSGothic", "MS Gothic" } };
    static const char *const OWN[] = { "Calibri", "Cambria", "Candara", "Consolas", "Constantia", "Corbel", "Georgia",
        "Verdana", "Tahoma", "Garamond", "Palatino", "Bookman", "Century", "Franklin", "Futura", "Optima",
        "Baskerville", "Didot", "Impact", "Lucida", "Open", "Roboto", "Lato", "Noto", "Source", "Liberation", "Carlito",
        "Caladea", "Ubuntu", "Montserrat", "Inter", "Poppins", "Raleway", "Merriweather", "Playfair", "Oswald",
        "Nunito", "Fira", "Menlo", "Monaco", "Aptos", "Bahnschrift", "Sitka", "Gabriola", "Rockwell", "Perpetua",
        "Bodoni", "Myriad", "Minion", "Gill", "Work", "Libre", "EB", "Crimson", "JetBrains", "Inconsolata", "Mulish",
        "Rubik", "Barlow", "Karla" };
    *o = 0;
    for (int i = 0; i < LEN(K); i++)
        if (!strncmp(raw, K[i].a, strlen(K[i].a))) {
            snprintf(o, n, "%s", K[i].b);
            return;
        }
    bool known = false;
    for (int i = 0; i < LEN(OWN) && !known; i++) known = !strncmp(raw, OWN[i], strlen(OWN[i]));
    if (!known) return;
    int k = 0;
    for (const char *s = raw; *s && *s != '-' && *s != ',' && k + 2 < n; s++) {
        if (s > raw && isupper((u8)*s) && islower((u8)s[-1]) && o[k - 1] != ' ') o[k++] = ' ';
        o[k++] = *s == '_' ? ' ' : *s;
    }
    o[k] = 0;
    static const char *const CUT[] = { " Bold", " Italic", " Regular", " Oblique", " Light", " Medium", " Semibold",
        " Semi", " MT", "PSMT", "MT", " Black" };
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < LEN(CUT); i++) {
            int a = strlen(o), b = strlen(CUT[i]);
            if (a > b + 2 && !strcmp(o + a - b, CUT[i])) o[a - b] = 0, again = true;
        }
    }
}

static bool banded(const struct work *w, const struct pline *l) {
    if (!w->bk || !w->bk->nband) return false;
    char t[100];
    rough(w->t, l->a, l->n, t, sizeof(t), NULL);
    for (int i = 0; i < w->bk->nband; i++) {
        const struct pbline *q = &w->bk->band[i];
        float y = q->foot ? w->h - l->y1 : l->y0;
        if (fabsf(y - q->y) < 4 && !strcmp(q->text, t)) return true;
    }
    return false;
}

// The same letter painted twice at nearly the same place: how some programs make bold letters and shadows. The upper
// one stays.
static void doubled(struct ptext *t) {
    int size = 64, dup = 0;
    while (size < t->n * 2) size *= 2;
    int *slot_ = malloc(size * sizeof(int)), *of = malloc((t->n + 1) * sizeof(int));
    if (!slot_ || !of) abort();
    memset(slot_, -1, size * sizeof(int));
    for (int i = 0; i < t->n; i++) {
        const struct pch *c = &t->c[i];
        of[i] = -1;
        if (c->u <= 32 || c->u == 0xA0 || c->flags & PT_HIDDEN || c->size < 1 || from_right(c->u) ||
            c->w < .1f * c->size)
            continue;
        float far = .13f * c->size;
        int gx = (int)floorf(c->x / 4), gy = (int)floorf(c->y / 4);
        for (int k = 0; k < 9 && of[i] < 0; k++) {
            u32 h =
                ((u32)(gx + k % 3 - 1) * 73856093u ^ (u32)(gy + k / 3 - 1) * 19349663u ^ c->u * 83492791u) & (size - 1);
            for (; slot_[h] >= 0; h = (h + 1) & (size - 1)) {
                const struct pch *q = &t->c[slot_[h]];
                if (q->u == c->u && fabsf(q->x - c->x) < far && fabsf(q->y - c->y) < far &&
                    fabsf(q->size - c->size) < .06f * c->size) {
                    of[i] = slot_[h], dup++;
                    break;
                }
            }
        }
        u32 h = ((u32)gx * 73856093u ^ (u32)gy * 19349663u ^ c->u * 83492791u) & (size - 1);
        while (slot_[h] >= 0) h = (h + 1) & (size - 1);
        slot_[h] = i;
    }
    for (int i = 0; i < t->n && dup > 2; i++) {
        if (of[i] < 0) continue;
        struct pch *a = &t->c[of[i]], *b = &t->c[i];
        if (a->rgb == b->rgb && fabsf(a->x - b->x) + fabsf(a->y - b->y) > .012f * b->size) b->flags |= PT_BOLD;
        a->u = ' ';
    }
    free(slot_), free(of);
}

static void covered(
    struct work *w) {  // letters below boxes that were painted later cannot be seen, nor white ones on the paper
    struct ptext *t = w->t;
    doubled(t);
    int *box = mem_get(&w->mem, (w->nm + 1) * sizeof(int)), n = 0, all = 0, gone = 0;
    for (int i = 0; i < w->nm; i++)
        if (w->m[i].kind == MK_BOX && w->m[i].solid && w->m[i].x1 - w->m[i].x0 > 3 && w->m[i].y1 - w->m[i].y0 > 3)
            box[n++] = i;
    u8 *hit = mem_get(&w->mem, t->n + 1);
    memset(hit, 0, t->n + 1);
    i64 steps = 0;
    for (int i = 0; i < t->n; i++) {
        const struct pch *c = &t->c[i];
        if (c->u <= 32 || c->flags & PT_HIDDEN) continue;
        float x = c->x + c->w / 2, y = c->y - .3f * c->size;
        bool in = false;
        all++;
        for (int k = n - 1; k >= 0 && !in && w->m[box[k]].at > c->under && ++steps < 40000000; k--) {
            const struct mark *m = &w->m[box[k]];
            in = x > m->x0 && x < m->x1 && y > m->y0 && y < m->y1;
        }
        if (!in && white(c->rgb) && !w->many) {
            in = true;
            for (int k = 0; k < w->nm && in && ++steps < 40000000; k++) {
                const struct mark *m = &w->m[k];
                if (m->at > c->under) break;
                if (m->kind != MK_LEVEL && m->kind != MK_PLUMB && x > m->x0 - 1 && x < m->x1 + 1 && y > m->y0 - 1 &&
                    y < m->y1 + 1)
                    in = m->kind == MK_BOX && white(m->rgb);
            }
            if (steps >= 40000000) in = false;
        }
        hit[i] = in, gone += in;
    }
    if (!gone || gone > .7f * all) return;
    for (int i = 0; i < t->n; i++)
        if (hit[i]) t->c[i].u = ' ';
}

static bool painted_between(
    const struct work *w, float x0, float x1, float y0, float y1) {  // the square of a legend, for example
    for (int i = 0; i < w->nth; i++) {
        const float *b = w->th[i].s.b;
        if (!w->th[i].gone && b[0] > x0 - 1 && b[2] < x1 + 1 && b[1] < y1 && b[3] > y0 && b[2] - b[0] > 1.5f &&
            b[3] - b[1] < 2 * (y1 - y0))
            return true;
    }
    return false;
}

// Columns that stand so close to each other that some lines nearly touch: the lines of the right one start below each
// other.
static int by_piece(const void *a, const void *b) {
    const struct piece *x = *(struct piece *const *)a, *y = *(struct piece *const *)b;
    return x->base != y->base ? cmp_float(&x->base, &y->base) : cmp_float(&x->x0, &y->x0);
}

static int word_at(const struct work *w, const struct piece *p, float x,
    float tol) {  // the letter behind a space that stands there, or 0
    const struct pch *c = w->t->c;
    int a = p->a, b = p->a + p->n;
    while (a < b) {  // the first one that is not left of it
        int m = (a + b) / 2;
        if (c[m].x < x - tol) a = m + 1;
        else b = m;
    }
    while (a < p->a + p->n && c[a].u == ' ') a++;
    return a > p->a && a < p->a + p->n && c[a].x < x + tol && c[a - 1].u == ' ' ? a : 0;
}

static bool column_at(
    const struct work *w, struct piece **v, int n, int i, float x) {  // of the piece v[i], x: where a word starts
    float z = v[i]->size, base = v[i]->base;
    int starts = 0, left = 0;
    for (int way = -1; way < 2; way += 2) {
        float last = base;
        for (int k = i + way; k >= 0 && k < n; k += way) {
            const struct piece *q = v[k];
            if (fabsf(q->base - last) > 4 * z || fabsf(q->base - base) > 14 * z) break;
            if (q->x0 < x - .3f * z && q->x1 > x + .3f * z) {
                if (!word_at(w, q, x, .13f * z)) break;  // words go on across it
            } else if (fabsf(q->x0 - x) < .13f * z) starts += fabsf(q->size - z) < .12f * z;
            else if (q->x1 < x + .1f * z && q->x1 > x - 30 * z && q->letters > 5) left++;
            else continue;
            last = q->base;
        }
    }
    return starts > 2 && left > 1;
}

static void close_columns(struct work *w) {
    if (w->np < 6 || w->np > 6000) return;
    int n = 0;
    struct piece **v = mem_get(&w->mem, (w->np + 1) * sizeof(*v));
    for (int i = 0; i < w->np; i++)
        if (!w->p[i]->gone && !w->p[i]->turn && !w->p[i]->slant) v[n++] = w->p[i];
    qsort(v, n, sizeof(*v), by_piece);
    for (int i = 0; i < n; i++) {
        struct piece *p = v[i];
        const struct pch *c = w->t->c;
        float z = p->size;
        for (int a = p->a + 1; a < p->a + p->n; a++) {  // a word in the middle of a line
            if (c[a - 1].u != ' ' || c[a].u == ' ' || c[a].x < p->x0 + 5 * z) continue;
            int e = a - 1;
            while (e > p->a && c[e].u == ' ') e--;
            if (c[a].op == c[e].op || c[a].x - c[e].x - c[e].w < .12f * z || !column_at(w, v, n, i, c[a].x)) continue;
            struct piece *q = cut_piece(w, p, a);
            q->col = q->x0;
            break;
        }
        if (p->col) continue;
        for (int k = i - 1; k >= 0 && p->base - v[k]->base < .4f * z && !p->col; k--)
            if (v[k]->x1 < p->x0 + .1f * z && p->x0 - v[k]->x1 < 2 * z && column_at(w, v, n, i, p->x0)) p->col = p->x0;
        for (int k = i + 1; k < n && v[k]->base - p->base < .4f * z && !p->col; k++)
            if (v[k]->x1 < p->x0 + .1f * z && p->x0 - v[k]->x1 < 2 * z && column_at(w, v, n, i, p->x0)) p->col = p->x0;
    }
    for (int i = 0; i < w->np; i++) {  // what is left of it does not reach it
        const struct piece *p = w->p[i];
        if (!p->col || p->gone) continue;
        for (int k = 0; k < w->np; k++) {
            struct piece *q = w->p[k];
            if (q != p && !q->gone && !q->turn && !q->slant && fabsf(q->base - p->base) < 4 * p->size &&
                q->x1 > p->col - 3 * p->size && q->x1 < p->col + .1f * p->size && q->x0 < p->col - 2 * p->size)
                q->lim = p->col;
        }
    }
}

static void pieces_of(struct work *w) {
    struct ptext *t = w->t;
    covered(w);
    int hidden = 0, seen = 0;
    for (int i = 0; i < t->n; i++)
        if (t->c[i].u > 32) t->c[i].flags &PT_HIDDEN ? hidden++ : seen++;
    bool ocr = hidden > seen * 4;  // text that was read from a scanned page and put below its picture
    for (int i = 0; i < t->nl; i++) {
        const struct pline *l = &t->l[i];
        int q = quarter(l->ux, l->uy), from = l->a, end = l->a + l->n;
        if (banded(w, l)) continue;
        for (int k = l->a; k <= end; k++) {
            if (k < end && !(t->c[k].u == ' ' || t->c[k].u == 0xA0)) continue;
            int e = k;
            while (e < end && (t->c[e].u == ' ' || t->c[e].u == 0xA0)) e++;
            if (k < end && k > from && e < end) {
                const struct pch *a = &t->c[k - 1], *b = &t->c[e];
                float gap = fabsf((b->x - a->x) * l->ux + (b->y - a->y) * l->uy) - (l->rtl ? b->w : a->w),
                      z = MIN(a->size, b->size);
                bool cut = gap >= 2 * z || (e - k > 2 && gap > 1.25f * z);
                if (!cut && w->nth && !q && !l->rtl && gap > .6f * z)
                    cut = painted_between(w, a->x + a->w, b->x, a->y - .7f * z, a->y);
                if (!cut) {
                    k = e - 1;
                    continue;
                }
            }
            if (k > from) {
                const struct pch *a = &t->c[from];
                bool out_ = a->x < -2 || a->y < -2 || a->x > w->w + 2 || a->y > w->h + a->size,
                     dark = (a->flags & PT_HIDDEN) != 0;
                int had = w->np;
                if (!out_ && dark == ocr) piece_add(w, from, k - from, q, l->size);
                if (w->np > had) {  // cut off by the edge of the page
                    struct piece *p = w->p[w->np - 1];
                    float lx = p->x1 - p->x0, ly = p->y1 - p->y0;
                    if (MIN(p->x1, w->w) - MAX(p->x0, 0) < .6f * lx || MIN(p->y1, w->h) - MAX(p->y0, 0) < .6f * ly)
                        w->np--;
                }
            }
            from = e, k = MAX(e - 1, k);
            if (e >= end) break;
        }
    }
    // letters that lie in the gaps of others on the same line, as in formulas: from left to right
    for (int i = 0; i < w->np; i++) {
        struct piece *p = w->p[i];
        const struct pch *c = t->c;
        if (p->turn || p->slant || p->n < 3) continue;
        for (int g = p->a + 1; g + 1 < p->a + p->n; g++) {
            int e = g;
            while (e < p->a + p->n && (c[e].u == ' ' || c[e].u == 0xA0)) e++;
            if (e == g || c[g - 1].u == ' ' || e >= p->a + p->n) continue;
            float x0 = c[g - 1].x + c[g - 1].w, x1 = c[e].x, z = p->size;
            if (x1 - x0 < .45f * z) continue;
            bool other = false;
            for (int k = 0; k < w->np && !other; k++) {
                const struct piece *q = w->p[k];
                if (q == p || q->gone || q->turn || q->slant || fabsf(q->base - p->base) > .4f * z || q->x1 < x0 ||
                    q->x0 > x1)
                    continue;
                for (int a = q->a; a < q->a + q->n && !other; a++)
                    other = c[a].u != ' ' && c[a].u != '.' && c[a].u != '_' && c[a].u != 0xB7 && c[a].u != 0x2026 &&
                        !from_right(c[a].u) && c[a].x > x0 - .2f * z && c[a].x + c[a].w < x1 + .2f * z;
            }
            if (!other) continue;
            cut_piece(w, p, e);
            break;  // the rest comes later
        }
    }
    // a mark and the text behind it are one, otherwise a list looks like two columns
    for (int i = 0; i + 1 < w->np; i++) {
        struct piece *p = w->p[i], *q = w->p[i + 1];
        if (p->gone || p->letters > 6 || p->turn || q->turn || q->a < p->a + p->n || q->a - p->a - p->n > 3 ||
            q->a - p->a > 20)
            continue;
        if (fabsf(p->base - q->base) > .4f * q->size || q->x0 < p->x1 || q->x0 - p->x1 > 5 * q->size) continue;
        char s[40];
        int k = 0;
        for (int a = p->a; a < p->a + p->n && k < 24; a++) k += put_u8(s + k, t->c[a].u);
        s[k] = 0;
        u32 u = t->c[p->a].u, f = t->c[q->a].u;
        if (!numbered(s) && !(p->letters == 1 && (sign(u) || dash(u)))) continue;
        if (isdigit((u8)*s) && !letter(f)) {  // numbers behind numbers are columns
            bool words = false;
            for (int a = q->a; a < q->a + q->n && !words && !isdigit((u8)s[k - 1]); a++) words = letter(t->c[a].u);
            if (!words) continue;
        }
        for (int a = p->a + p->n; a < q->a; a++) t->c[a].u = ' ';
        p->n = q->a + q->n - p->a, q->gone = true;
        measure(w, p);
        w->p[i + 1] = p, w->p[i] = q;  // more may follow
    }
    int o = 0;
    for (int i = 0; i < w->np; i++)
        if (!w->p[i]->gone) w->p[o++] = w->p[i];
    w->np = o;
    close_columns(w);
}

static void fonts_of(struct work *w) {
    struct pbpage *o = w->o;
    o->nfont = w->t->nfont;
    if (!(o->font = calloc(o->nfont + 1, sizeof(*o->font)))) abort();
    w->signs = mem_get(&w->mem, o->nfont + 1);
    for (int i = 0; i < o->nfont; i++) {
        const char *s = w->t->font[i], *plus = strchr(s, '+');
        if (plus && plus - s == 6) s = plus + 1;
        w->signs[i] = !strncmp(s, "Symbol", 6) || strcasestr(s, "wingdings") || strcasestr(s, "webdings");
    }
    for (int i = 0; i < o->nfont; i++) face_name(w->t->font[i], o->font[i].name, sizeof(o->font[i].name));
    for (int i = w->t->n - 1; i >= 0; i--) {
        const struct pch *c = &w->t->c[i];
        if (c->u > 32 && c->font < o->nfont)
            o->font[c->font].kind = c->flags & PT_MONO ? 2 : c->flags & PT_SERIF ? 1 : 0;
    }
}

static void work_end(struct work *w) {
    for (int i = 0; i < w->nth; i++) free(w->th[i].s.op), free(w->th[i].s.xy);
    free(w->th), w->th = NULL, w->nth = w->cth = 0;
    free(w->m), free(w->k), free(w->p), free(w->fig), mem_free(&w->mem), pt_free(w->t);
    w->fig = NULL, w->nfig = 0, w->m = NULL, w->k = NULL, w->p = NULL, w->t = NULL,
    w->nm = w->cm = w->np = w->cp = w->count = 0;
}

static float edge_of(float *v, int n) {  // the place furthest left where many lines start; sorts them
    qsort(v, n, sizeof(float), cmp_float);
    for (int i = 0; i < n; i++) {
        int k = i;
        while (k < n && v[k] - v[i] < 1.5f) k++;
        if (k - i >= MAX(3, .3f * n)) return v[i];
    }
    return v[n / 20];
}

struct pbpage *pb_page(struct pbfile *f, int page, const struct pbbook *b, unsigned what) {
    struct pbpage *o = calloc(1, sizeof(*o));
    if (!o) abort();
    struct work w = { .d = f->d,
        .page = page,
        .what = what,
        .bk = b,
        .o = o,
        .body = b && b->body > 0 ? b->body : 10,
        .lead = b ? b->lead : 0,
        .pic = 200 / 72.f,
        .prose = b && b->kind != 2 };
    struct prhook h = { .arg = &w, .shape = on_shape, .picture = on_picture };
    unsigned how = PR_NOTES | PR_FEW;
    if (what & PBW_WHOLE) {
        struct pdpage at;
        if (!pd_page(f->d, page, &at)) return o;
        w.w = o->w = at.w, w.h = o->h = at.h, o->page = page, w.pic = (f->dpi > 0 ? f->dpi : 150) / 72;
        float all[4] = { 0, 0, at.w, at.h };
        struct blist one = { 0 };
        struct pbpic *k = drawing_of(&w, all, 0);
        if (k)
            k->whole = true, block_add(&one, (struct pblock){ .kind = PB_PICTURE, .x1 = at.w, .y1 = at.h, .pic = k });
        o->b = one.b, o->nb = one.n;
        pd_rest(f->d);
        return o;
    }
    w.t = pt_load_at(f->d, page, 0, how, &h);
    int way[4] = { 0 }, best = 0;
    for (int i = 0; i < w.t->nl; i++) {
        int q = quarter(w.t->l[i].ux, w.t->l[i].uy);
        if (q >= 0) way[q] += w.t->l[i].n;
    }
    for (int i = 1; i < 4; i++)
        if (way[i] > way[best]) best = i;
    if (best && way[best] > 20 && way[best] > way[0] * 2) {  // the page lies on its side
        work_end(&w);
        w.turn = (4 - best) & 3;
        w.t = pt_load_at(f->d, page, w.turn, how, &h);
    }
    w.w = o->w = w.t->w, w.h = o->h = w.t->h, o->page = page, o->turn = w.turn;
    int painted = w.count;
    w.count = 0;                        // marks that are added later belong to nothing in the file
    if (what & PBW_SLIDE) w.bk = NULL;  // everything stays where it is
    if (!(w.k = calloc(w.t->n + 1, sizeof(*w.k)))) abort();
    struct blist found = { 0 }, to = { 0 };
    w.to = &to;
    fonts_of(&w);
    if (unreadable(&w)) {  // its picture says more
        pb_page_free(o);
        work_end(&w);
        o = what & PBW_PICTURES ? pb_page(f, page, b, PBW_WHOLE) : calloc(1, sizeof(*o));
        if (!o) abort();
        o->scan = true;
        return o;
    }
    pieces_of(&w);
    int letters = 0;
    for (int i = 0; i < w.np; i++) letters += w.p[i]->letters;
    for (int i = 0; i < w.nm && letters < 3; i++) {  // nothing but a picture
        const struct mark *m = &w.m[i];
        if (m->kind == MK_PIC && (m->x1 - m->x0) * (m->y1 - m->y0) > .6f * w.w * w.h) o->scan = true;
    }
    links(&w);
    underlines(&w);
    if (!(what & PBW_SLIDE)) figures(&w);
    grids(&w, &found);
    if (what & PBW_SLIDE) {
        clouds(&w, &found);
        things_out(&w, painted);
        o->b = to.b, o->nb = to.n;
        free(found.b);
        work_end(&w);
        pd_rest(f->d);
        return o;
    }
    int tables = found.n;
    drawings(&w, &found);
    struct item *it = mem_get(&w.mem, (w.np + found.n + 1) * sizeof(*it)),
                **v = mem_get(&w.mem, (w.np + found.n + 1) * sizeof(*v));
    int n = 0, lines = 0;
    float x0 = b ? b->left : 1e9f, x1 = b ? w.w - b->right : 0, *from = mem_get(&w.mem, (w.np + 1) * sizeof(float)),
          *to_ = mem_get(&w.mem, (w.np + 1) * sizeof(float));
    for (int i = 0; i < w.np; i++) {
        struct piece *p = w.p[i];
        if (p->gone) continue;
        it[n++] = (struct item){ p->x0, p->y0, p->lim > 0 ? MIN(p->x1, p->lim - MAX(4.5f, w.body * .75f) - 1) : p->x1,
            p->y1, p, NULL };
        if (!b) x0 = MIN(x0, p->x0), x1 = MAX(x1, p->x1);
        if (p->letters > 12 && !p->turn && fabsf(p->size - w.body) < 1.6f) from[lines] = p->x0, to_[lines++] = p->x1;
    }
    if (lines > 5 && b) {  // left and right pages of a book
        float a = edge_of(from, lines), z;
        qsort(to_, lines, sizeof(float), cmp_float), z = to_[lines - 1 - lines / 20];
        for (int i = 0, k; i < lines && from[i] < a - 2;
            i = k) {  // tables of contents: few lines of the first level, many of the others
            for (k = i + 1; k < lines && from[k] - from[i] < 1.5f; k++) {}
            if (k - i < 3 || from[i] < a - 40) continue;
            a = from[i];
            break;
        }
        if (a < x0 + 40) x0 = a;
        if (z > x1 - 40) x1 = z;
    }
    for (int i = 0; i < found.n; i++) {
        struct pblock *k = &found.b[i];
        if (i >= tables && into_cell(&found, tables, k)) continue;
        it[n++] = (struct item){ k->x0, k->y0, k->x1, k->y1, NULL, k };
    }
    for (int i = 0; i < n; i++) v[i] = &it[i];
    if (!spread(&w, v, n)) region(&w, v, n, MAX(x0, 0), MIN(x1, w.w), 0);
    rules(&w, &to);
    o->b = to.b, o->nb = to.n;
    free(found.b);
    work_end(&w);
    pd_rest(f->d);
    return o;
}

static void block_free(struct pblock *b) {
    if (b->p) free(b->p->s), free(b->p->r), free(b->p);
    if (b->pic) free(b->pic->data), free(b->pic);
    if (!b->t) return;
    for (int i = 0; i < b->t->nc; i++) {
        for (int k = 0; k < b->t->c[i].nb; k++) block_free(&b->t->c[i].b[k]);
        free(b->t->c[i].b);
    }
    free(b->t->x), free(b->t->y), free(b->t->c), free(b->t);
}

void pb_page_free(struct pbpage *p) {
    if (!p) return;
    for (int i = 0; i < p->nb; i++) block_free(&p->b[i]);
    for (int i = 0; i < p->nlink; i++) free(p->link[i]);
    for (int i = 0; i < p->nsh; i++) {
        free(p->sh[i].op), free(p->sh[i].xy);
        if (p->sh[i].pic) free(p->sh[i].pic->data), free(p->sh[i].pic);
    }
    free(p->b), free(p->link), free(p->sh), free(p->font), free(p);
}

// ---- what the pages have in common
// ---------------------------------------------------------------------------------------------------
struct edge_line {
    char text[100];
    float y, x0, x1, size;
    int page, num, a, n;
    bool foot, lone;
    char *full;
};

static void full_text(const struct ptext *t, const struct pline *l, char *o, int n) {
    int k = 0;
    for (int i = l->a; i < l->a + l->n && k + 5 < n; i++) {
        u32 u = t->c[i].u;
        if (u == 0xA0) u = ' ';
        if (u < 32 || (u == ' ' && k && o[k - 1] == ' ')) continue;
        k += put_u8(o + k, u);
    }
    while (k && o[k - 1] == ' ') k--;
    o[k] = 0;
}

static char *band_text(
    const struct edge_line *e, int n, bool foot, int page, int off, int pages, float w) {  // "left|centre|right"
    char part[3][160] = { "", "", "" }, o[520];
    for (int i = 0; i < n; i++) {
        if (e[i].foot != foot || e[i].page != page) continue;
        float mid = (e[i].x0 + e[i].x1) / 2 / w;
        int at = mid < .4f && e[i].x0 < .35f * w ? 0 : mid > .6f ? 2 : 1;
        char *p = part[at];
        int k = strlen(p);
        if (k) p[k++] = ' ';
        for (const char *s = e[i].full; *s && k + 12 < (int)sizeof(part[0]);) {
            if (!isdigit((u8)*s)) {
                if (*s == '|' || *s == '{') p[k++] = '/';
                else p[k++] = *s;
                s++;
                continue;
            }
            int v = 0, c = 0;
            while (isdigit((u8)s[c]) && c < 8) v = v * 10 + s[c++] - '0';
            bool part_ = (s > e[i].full && (s[-1] == '.' || s[-1] == ',')) ||
                ((s[c] == '.' || s[c] == ',') && isdigit((u8)s[c + 1]));
            if (v == page + off && !part_) k += sprintf(p + k, "{page}");
            else if (v == pages && strstr(e[i].full, "of")) k += sprintf(p + k, "{pages}");
            else memcpy(p + k, s, c), k += c;
            s += c;
        }
        p[k] = 0;
    }
    if (!*part[0] && !*part[1] && !*part[2]) return NULL;
    snprintf(
        o, sizeof(o), "%s%s%s%s%s", part[0], *part[1] || *part[2] ? "|" : "", part[1], *part[2] ? "|" : "", part[2]);
    return strdup(o);
}

static void info(struct pdfin *d, const char *key, char *b, int n) {
    const struct obj *o = pd_get(d, pd_get(d, &d->trailer, "Info"), key);
    *b = 0;
    if (o->t == O_STR) pd_str(o, b, n);
}

// n values that count w[] each; the one that `part` of all are not above
static float heavy(const float *v, const int *w, int n, float part) {
    float best = 1e9f, all = 0;
    for (int i = 0; i < n; i++) all += w[i];
    for (int i = 0; i < n; i++) {
        float below = 0;
        for (int k = 0; k < n; k++) below += v[k] <= v[i] ? w[k] : 0;
        if (below >= part * all && v[i] < best) best = v[i];
    }
    return best;
}

static bool two_pages(const struct ptext *t) {  // the same question as spread(), only for lines of text
    if (t->w < 1.15f * t->h || t->nl < 8) return false;
    float *v = malloc(t->nl * 2 * sizeof(float)), end, room = 0, at = 0;
    int n = 0, left = 0, right = 0, same = 0;
    if (!v) abort();
    for (int i = 0; i < t->nl; i++)
        if (t->l[i].n) v[2 * n] = t->l[i].x0, v[2 * n + 1] = t->l[i].x1, n++;
    qsort(v, n, 2 * sizeof(float), cmp_float);
    end = n ? v[1] : 0;
    for (int i = 1; i < n; i++) {
        float g = v[2 * i] - end, mid = (v[2 * i] + end) / 2;
        if (g > MAX(18, room) && mid > .4f * t->w && mid < .6f * t->w) room = g, at = mid;
        end = MAX(end, v[2 * i + 1]);
    }
    free(v);
    if (!at) return false;
    for (int i = 0; i < t->nl; i++) {
        if (!t->l[i].n) continue;
        if (t->l[i].x0 > at) {
            right++;
            continue;
        }
        left++;
        for (int k = 0; k < t->nl; k++)
            if (t->l[k].n && t->l[k].x0 > at && fabsf(t->c[t->l[k].a].y - t->c[t->l[i].a].y) < 1) {
                same++;
                break;
            }
    }
    return left > 2 && right > 2 && same < .7f * left;
}

// the same words; the numbers in them are equal or count the pages, no gets the one that does on page a
static bool same_band(const struct edge_line *a, const struct edge_line *b, int *no) {
    const char *x = a->full, *y = b->full;
    int d = b->page - a->page;
    *no = -1;
    while (*x || *y) {
        if (isdigit((u8)*x) && isdigit((u8)*y)) {
            char *xe, *ye;
            long p = strtol(x, &xe, 10), q = strtol(y, &ye, 10);
            if (d && q - p == d && p < 100000) *no = p;
            else if (p != q) return false;
            x = xe, y = ye;
            continue;
        }
        if (*x != *y) return false;
        x++, y++;
    }
    return true;
}

struct pbbook *pb_survey(struct pbfile *f) {
    struct pbbook *o = calloc(1, sizeof(*o));
    enum { MOST = 40, SIZES = 400 };
    int all = f->to - f->from, n = MIN(all, MOST), ne = 0, ce = 0, nx = 0;
    double *size = calloc(SIZES, sizeof(double)), step[200] = { 0 };
    struct edge_line *e = NULL;
    struct {
        char name[48];
        double n;
        u8 kind;
    } face[60];
    int nface = 0;
    if (!o || !size) abort();
    info(f->d, "Title", o->title, sizeof(o->title)), info(f->d, "Author", o->author, sizeof(o->author));
    struct pmark *mk = NULL;
    int nmk = pd_outline(f->d, &mk);
    if (nmk > 0 && (o->cont = calloc(nmk, sizeof(*o->cont))))
        for (int i = 0; i < nmk; i++)
            if (mk[i].title && mk[i].to.page >= 0)
                o->cont[o->ncont++] = (struct pbhead){ strdup(mk[i].title), mk[i].to.page, mk[i].level };
    if (mk) pd_marks_free(mk, nmk);
    float X0[MOST], X1[MOST], Y0[MOST], Y1[MOST], W[MOST], H[MOST];
    int many[MOST];
    for (int i = 0; i < n; i++) {
        int page = f->from +
            (all > MOST ? (int)((i & ~1) * (float)(all - 1) / (MOST - 1)) + (i & 1)
                        : i);  // pairs, for left and right pages
        page = MIN(page, f->to - 1);
        struct ptext *t = pt_load(f->d, page, 0);
        W[i] = t->w, H[i] = t->h;
        int top[4], bot[4], nt = 0, nb = 0;
        for (int k = 0; k < t->n; k++) {
            const struct pch *c = &t->c[k];
            if (c->size < 2 || !(letter(c->u) || (c->u >= '0' && c->u <= '9'))) continue;
            size[CLAMP((int)(c->size * 2 + .5f), 0, SIZES - 1)]++;
        }
        float right = 0;
        for (int k = 0; k < t->nl; k++)
            if (t->l[k].n > 12 && !quarter(t->l[k].ux, t->l[k].uy)) right = MAX(right, t->l[k].x1);
        for (int k = 0; k < t->nl; k++) {
            const struct pline *l = &t->l[k];
            if (quarter(l->ux, l->uy) || !l->n || l->y1 < 0 || l->y0 > t->h || l->x1 < 0 || l->x0 > t->w) continue;
            const struct pch *c = &t->c[l->a];
            char name[48];
            snprintf(name, sizeof(name), "%s", c->font < t->nfont ? t->font[c->font] : "");
            int q = 0;
            while (q < nface && strcmp(face[q].name, name)) q++;
            if (q == nface && nface < LEN(face))
                memcpy(face[nface].name, name, sizeof(name)), face[nface].n = 0,
                                                              face[nface++].kind = c->flags & PT_MONO ? 2
                    : c->flags & PT_SERIF                                                             ? 1
                                                                                                      : 0;
            if (q < nface) face[q].n += l->n;
            if (k && t->l[k - 1].n > 12 && l->n > 3) {
                const struct pch *b = &t->c[t->l[k - 1].a];
                float s = (c->y - b->y) / MAX(c->size, 1);
                // the next line of the same paragraph: the one before had no room for more
                bool goes = s < 1.5f || (t->l[k - 1].x1 > right - 5 * c->size && right > .6f * t->w);
                if (fabsf(b->size - c->size) < .3f && s > .8f && s < 2.9f && goes &&
                    MIN(l->x1, t->l[k - 1].x1) > MAX(l->x0, t->l[k - 1].x0))
                    step[(int)(s * 50)] += l->n;
            }
            // the lines next to the edges
            if (l->y0 < .16f * t->h) {
                if (nt < 4) top[nt++] = k;
                else
                    for (int m = 0; m < 4; m++)
                        if (l->y0 < t->l[top[m]].y0) {
                            top[m] = k;
                            break;
                        }
            }
            if (l->y1 > .84f * t->h) {
                if (nb < 4) bot[nb++] = k;
                else
                    for (int m = 0; m < 4; m++)
                        if (l->y1 > t->l[bot[m]].y1) {
                            bot[m] = k;
                            break;
                        }
            }
        }
        for (int m = 0; m < nt + nb; m++) {
            const struct pline *l = &t->l[m < nt ? top[m] : bot[m - nt]];
            if (ne == ce && !(e = realloc(e, (ce = ce * 2 + 64) * sizeof(*e)))) abort();
            struct edge_line *q = &e[ne++];
            char s[300];
            *q = (struct edge_line){ .foot = m >= nt,
                .page = page,
                .x0 = l->x0,
                .x1 = l->x1,
                .size = l->size,
                .y = m >= nt ? t->h - l->y1 : l->y0 };
            rough(t, l->a, l->n, q->text, sizeof(q->text), &q->num);
            full_text(t, l, s, sizeof(s));
            q->full = strdup(s), q->lone = true;
            for (int k = 0; k < t->nl && q->lone; k++)
                q->lone = &t->l[k] == l || !t->l[k].n || t->l[k].y1 < l->y0 - 2.2f * l->size ||
                    t->l[k].y0 > l->y1 + 2.2f * l->size;
        }
        pt_free(t);
        pd_rest(f->d);
        cv_part(.12f * (i + 1) / n);
    }
    // letters
    double most = 0;
    int bi = 20;
    for (int i = 4; i + 1 < SIZES; i++) {
        double s = size[i] + size[i - 1] * .5 + size[i + 1] * .5;
        if (s > most) most = s, bi = i;
    }
    o->body = most > 0 ? bi / 2.f : 11;
    int nh = 0;
    for (int i = SIZES - 1; i > o->body * 2 * 1.11f && nh < 4; i--)
        if (size[i] > 1 && (!nh || o->size[nh - 1] - i / 2.f > .7f)) o->size[nh++] = i / 2.f;
    int fb = 0;
    for (int i = 1; i < nface; i++)
        if (face[i].n > face[fb].n) fb = i;
    if (nface) face_name(face[fb].name, o->face, sizeof(o->face)), o->kind = face[fb].kind;
    most = 0;
    for (int i = 40; i < 145; i++)
        if (step[i] + step[i + 1] + step[i - 1] > most)
            most = step[i] + step[i + 1] + step[i - 1], o->lead = i / 50.f + .01f;
    if (!o->lead) o->lead = pb_natural(o->face, o->kind);
    // what comes again on many pages: headers and footers
    int off = -1000000, votes = 0;
    bool *band = calloc(ne + 1, 1);
    for (int i = 0; i < ne; i++) {
        int same = 0, count = 0, last = -1, shift = 0;
        for (int k = 0; k < ne; k++) {
            if (e[k].foot != e[i].foot || e[k].page == last || fabsf(e[k].y - e[i].y) > 3 ||
                fabsf(e[k].size - e[i].size) > .4f || strcmp(e[k].text, e[i].text))
                continue;
            int no;
            if (k != i && !same_band(&e[i], &e[k], &no)) continue;
            same++, last = e[k].page;
            if (k == i) count++;
            else if (no >= 0) count++, shift = no - e[i].page;
        }
        if (n == 1) {  // only the number of the page can be told from the text
            static const char *NO[] = { "#", "- # -", "-#-", "– # –", "—#—", "#/#", "# / #", "#|#", "Page #", "page #",
                "Page # of #", "Page #/#", "Seite #", "Seite # von #", "p. #", "[#]", "(#)" };
            for (int k = 0; k < LEN(NO) && e[i].lone; k++) band[i] |= !strcmp(e[i].text, NO[k]);
            if (band[i] && e[i].num == e[i].page + 1) off = 1;
            continue;
        }
        int need = n <= 3 ? 2 : MAX(3, n * .22f);
        bool only = !strcmp(e[i].text, "#") || !*e[i].text;
        if (same < need || !*e[i].text || (only && count < need) || e[i].size > o->body * 1.6f) continue;
        band[i] = true;
        if (count >= need && count > votes && count > 1) votes = count, off = shift;
    }
    int page[2] = { -1, -1 }, lines[2] = { 0 };
    for (int i = 0; i < ne; i++) {  // the page with most of them shows how they look
        if (!band[i]) continue;
        int k = 0;
        for (int m = 0; m < ne; m++) k += band[m] && e[m].page == e[i].page && e[m].foot == e[i].foot;
        if (k > lines[e[i].foot]) lines[e[i].foot] = k, page[e[i].foot] = e[i].page;
        bool known = false;
        for (int m = 0; m < o->nband && !known; m++)
            known =
                o->band[m].foot == e[i].foot && fabsf(o->band[m].y - e[i].y) < 1 && !strcmp(o->band[m].text, e[i].text);
        if (known) continue;
        if (!(o->band = realloc(o->band, (o->nband + 1) * sizeof(*o->band)))) abort();
        o->band[o->nband] = (struct pbline){ .y = e[i].y, .foot = e[i].foot };
        memcpy(o->band[o->nband++].text, e[i].text, sizeof(e[i].text));
    }
    struct edge_line *b = malloc((ne + 1) * sizeof(*b));
    int nb = 0;
    for (int i = 0; i < ne; i++)
        if (band[i]) b[nb++] = e[i];
    for (int i = 0; i < n; i++) {  // size of the pages
        int same = 0, was = 0;
        for (int k = 0; k < n; k++)
            same += fabsf(W[k] - W[i]) < 2 && fabsf(H[k] - H[i]) < 2,
                was += fabsf(W[k] - o->w) < 2 && fabsf(H[k] - o->h) < 2;
        if (same > was) o->w = W[i], o->h = H[i];
    }
    o->head = band_text(b, nb, false, page[0], off, f->n, o->w),
    o->foot = band_text(b, nb, true, page[1], off, f->n, o->w);
    free(b), free(band);
    for (int i = 0; i < ne; i++) free(e[i].full);
    free(e), free(size);
    // the room around the text
    int ends_there = 0, twos = 0;
    for (int i = 0; i < MIN(n, 12); i++) {
        int page_ = f->from + (all > 12 ? (int)(i * (float)(all - 1) / 11) : i);
        struct work w = { .bk = o };
        w.t = pt_load(f->d, page_, 0);
        w.w = w.t->w, w.h = w.t->h;
        bool two = two_pages(w.t);
        if (two) twos++;
        X0[nx] = Y0[nx] = 1e9f, X1[nx] = Y1[nx] = -1e9f;
        float *va = malloc((w.t->nl + 1) * 2 * sizeof(float)), *vz = va + w.t->nl + 1;
        int nv = 0;
        if (!va) abort();
        for (int k = 0; k < w.t->nl && fabsf(w.w - o->w) < 2; k++) {
            struct pline *l = &w.t->l[k];
            if (two && l->x0 > w.w / 2 - 2) l->x0 -= w.w / 2, l->x1 -= w.w / 2;
            if (quarter(l->ux, l->uy) || l->n < 1 || banded(&w, l) || l->x0 < 4 || l->x1 > w.w - 4) continue;
            X0[nx] = MIN(X0[nx], l->x0), X1[nx] = MAX(X1[nx], l->x1), Y0[nx] = MIN(Y0[nx], l->y0),
            Y1[nx] = MAX(Y1[nx], l->y1);
            if (l->n > 12 && fabsf(l->size - o->body) < 1.6f) va[nv] = l->x0, vz[nv++] = l->x1;
        }
        if (nv > 8)
            qsort(va, nv, sizeof(float), cmp_float), qsort(vz, nv, sizeof(float), cmp_float),
                X0[nx] = edge_of(va, nv), X1[nx] = vz[nv - 1 - nv / 20];
        free(va);
        for (int k = 0; k < w.t->nl; k++) ends_there += w.t->l[k].x1 > X1[nx] - 1.5f;
        many[nx] = nv + 1;
        if (X1[nx] > X0[nx]) nx++;
        pt_free(w.t);
        pd_rest(f->d);
    }
    if (twos * 2 > MIN(n, 12)) o->spread = true, o->w /= 2;
    o->left = o->right = 56, o->top = o->bottom = 56;
    if (nx) {
        o->left = clampf(heavy(X0, many, nx, .4f), 14, .35f * o->w),
        o->right = clampf(o->w - heavy(X1, many, nx, .6f), 14, .35f * o->w);
        qsort(Y0, nx, sizeof(float), cmp_float), qsort(Y1, nx, sizeof(float), cmp_float);
        o->top = clampf(Y0[nx / 4], 18, .3f * o->h), o->bottom = clampf(o->h - Y1[nx - 1 - nx / 4], 18, .3f * o->h);
        if (o->right > o->left && (o->right < o->left + 45 || nx < 3) && ends_there < 4 * nx)
            o->right = o->left;  // short lines say nothing about the right side
        if (nx < 3 && o->bottom > o->top) o->bottom = MIN(o->bottom, MAX(o->top, 40));
    }
    return o;
}

void pb_book_free(struct pbbook *b) {
    if (!b) return;
    for (int i = 0; i < b->ncont; i++) free(b->cont[i].text);
    free(b->cont), free(b->head), free(b->foot), free(b->band), free(b);
}
