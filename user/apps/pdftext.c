// SPDX-License-Identifier: GPL-3.0-or-later
#include "pdftext.h"

struct gather {
    struct ptext *t;
    struct pfont *last;
    int lastn;
    int run;  // the first letter of the run being gathered
    const struct prhook *also;
    int seen;  // shapes and pictures so far
};

static void pt_add(struct ptext *t, struct pch c) {
    if (t->n == t->cc) {
        if (t->n >= 1000000) {
            t->cut = true;
            return;
        }
        t->cc = t->cc * 2 + 500;
        if (!(t->c = realloc(t->c, t->cc * sizeof(*t->c)))) abort();
    }
    t->c[t->n++] = c;
}

static int font_no(struct gather *g, struct pfont *f) {
    if (g->last == f) return g->lastn;
    const char *s = strlen(f->name) > 7 && f->name[6] == '+' ? f->name + 7 : f->name;
    struct ptext *t = g->t;
    int i = 0;
    while (i < t->nfont && strncmp(t->font[i], s, 47)) i++;
    if (i == t->nfont) {
        if (i >= 250) return 0;
        if (!(t->font = realloc(t->font, (i + 1) * sizeof(*t->font)))) abort();
        snprintf(t->font[i], sizeof(t->font[i]), "%.47s", s), t->nfont++;
    }
    g->last = f, g->lastn = i;
    return i;
}

static bool is_rtl(u32 c) {
    return (c >= 0x590 && c < 0x900) || (c >= 0xFB1D && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF);
}
static bool is_strong(u32 c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c < 0x590) || (c >= 0x900 && c < 0x2000) ||
        (c >= 0x2C00 && c < 0xFB00);
}

static const u8 AF[] = {
    // Arabic letters as they are written in a word, from U+FE70 and from U+FB50: the letter itself, less 0x600
    75,
    75,
    76,
    0,
    77,
    0,
    78,
    78,
    79,
    79,
    80,
    80,
    81,
    81,
    82,
    82,
    33,
    34,
    34,
    35,
    35,
    36,
    36,
    37,
    37,
    38,
    38,
    38,
    38,
    39,
    39,
    40,
    40,
    40,
    40,
    41,
    41,
    42,
    42,
    42,
    42,
    43,
    43,
    43,
    43,
    44,
    44,
    44,
    44,
    45,
    45,
    45,
    45,
    46,
    46,
    46,
    46,
    47,
    47,
    48,
    48,
    49,
    49,
    50,
    50,
    51,
    51,
    51,
    51,
    52,
    52,
    52,
    52,
    53,
    53,
    53,
    53,
    54,
    54,
    54,
    54,
    55,
    55,
    55,
    55,
    56,
    56,
    56,
    56,
    57,
    57,
    57,
    57,
    58,
    58,
    58,
    58,
    65,
    65,
    65,
    65,
    66,
    66,
    66,
    66,
    67,
    67,
    67,
    67,
    68,
    68,
    68,
    68,
    69,
    69,
    69,
    69,
    70,
    70,
    70,
    70,
    71,
    71,
    71,
    71,
    72,
    72,
    73,
    73,
    74,
    74,
    74,
    74,
    68,
    68,
    68,
    68,
    68,
    68,
    68,
    68,
};
static const u8 AP[] = {
    113,
    113,
    123,
    123,
    123,
    123,
    126,
    126,
    126,
    126,
    128,
    128,
    128,
    128,
    122,
    122,
    122,
    122,
    127,
    127,
    127,
    127,
    121,
    121,
    121,
    121,
    164,
    164,
    164,
    164,
    166,
    166,
    166,
    166,
    132,
    132,
    132,
    132,
    131,
    131,
    131,
    131,
    134,
    134,
    134,
    134,
    135,
    135,
    135,
    135,
    141,
    141,
    140,
    140,
    142,
    142,
    136,
    136,
    152,
    152,
    145,
    145,
    169,
    169,
    169,
    169,
    175,
    175,
    175,
    175,
    179,
    179,
    179,
    179,
    177,
    177,
    177,
    177,
    186,
    186,
    187,
    187,
    187,
    187,
    192,
    192,
    193,
    193,
    193,
    193,
    190,
    190,
    190,
    190,
    210,
    210,
    211,
    211,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    173,
    173,
    173,
    173,
    199,
    199,
    198,
    198,
    200,
    200,
    199,
    203,
    203,
    197,
    197,
    201,
    201,
    208,
    208,
    208,
    208,
    73,
    73,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    38,
    204,
    204,
    204,
    204,
};

static int spread(u32 c, u32 *o) {  // letters that are two or three in one, and forms that depend on the neighbours
    static const char *const F[] = { "ff", "fi", "fl", "ffi", "ffl", "st", "st" };
    if (c >= 0xFB00 && c <= 0xFB06) {
        const char *s = F[c - 0xFB00];
        int n = 0;
        while (s[n]) o[n] = s[n], n++;
        return n;
    }
    if (c >= 0xFE70 && c < 0xFE70 + sizeof(AF)) {
        o[0] = AF[c - 0xFE70] ? 0x600 + AF[c - 0xFE70] : c;
        if (c < 0xFEF5) return 1;
        static const u8 ALEF[] = { 0x22, 0x23, 0x25, 0x27 };
        return o[0] = 0x644, o[1] = 0x600 + ALEF[(c - 0xFEF5) / 2], 2;
    }
    if (c >= 0xFB50 && c < 0xFB50 + sizeof(AP) && AP[c - 0xFB50]) return o[0] = 0x600 + AP[c - 0xFB50], 1;
    return o[0] = c, 1;
}

static void on_glyph(void *arg, const struct prglyph *q) {
    struct gather *g = arg;
    struct ptext *t = g->t;
    float full = hypotf(q->dx, q->dy), own = fabsf(pf_width(q->font, q->code, q->code)) * q->size;
    // the way the text runs
    float ux, uy;
    if (full > .001f) ux = q->dx / full, uy = q->dy / full;
    else {
        float l = hypotf(q->ux, q->uy);
        if (l < .001f) return;
        ux = -q->uy / l, uy = q->ux / l;
    }
    if (q->font->cid) own = full;
    float w = own > 0 && own < full * 4 ? MIN(own, full) : full;
    int n = 0;
    u32 one[24];
    for (int i = 0; i < q->nu && i < 8; i++) n += spread(q->u[i], one + n);
    if (!n) n = 1, one[0] = 0xFFFD;
    if (one[0] == 0xFFFD && q->nraw &&
        q->font->kind != FK_T3) {  // the file does not say what it means: nothing to see is a space
        u32 code, cid;
        float wide;
        const struct ppath *p =
            pf_next(q->font, q->raw, q->nraw, &code, &cid) > 0 ? pf_outline(q->font, code, cid, &wide) : NULL;
        if (!p || !p->n) one[0] = ' ';
    }
    u8 fl = (q->font->bold ? PT_BOLD : 0) | (q->font->italic ? PT_ITALIC : 0) | (q->font->mono ? PT_MONO : 0) |
        (q->font->serif ? PT_SERIF : 0) | ((q->mode & 3) == 3 ? PT_HIDDEN : 0);
    int no = font_no(g, q->font);
    // the same letter again at nearly the same place: that is how some programs make it bold
    for (int i = t->n - 1; i >= 0 && i > t->n - 60; i--) {
        const struct pch *c = &t->c[i];
        if (c->u == one[0] && fabsf(c->x - q->x) < q->size * .1f && fabsf(c->y - q->y) < q->size * .1f &&
            fabsf(c->size - q->size) < .1f && c->op != q->op)
            return;
    }
    for (int i = 0; i < n; i++)
        pt_add(t,
            (struct pch){ one[i], q->rgb, q->x + ux * w * i / n, q->y + uy * w * i / n, w / n, q->size, q->op, q->at,
                fl, no, MIN(g->seen, 65535) });
    // the direction is kept for the lines
    struct pline *l = t->nl ? &t->l[t->nl - 1] : NULL;
    int a = t->n - n;
    bool same = false;
    if (l && l->ux * ux + l->uy * uy > .998f) {
        const struct pch *e = &t->c[a - 1], *s = &t->c[l->a];
        float dx = q->x - e->x, dy = q->y - e->y, along = dx * ux + dy * uy - e->w,
              off = (q->x - s->x) * -uy + (q->y - s->y) * ux, z = MAX(q->size, e->size);
        float offl = dx * -uy + dy * ux;
        same = (fabsf(off) < z * .35f || (fabsf(offl) < z * .5f && fabsf(off) < l->size * .75f)) &&
            along > -z * (is_rtl(one[0]) ? 200 : .6f) && along < z * 1.6f;
        if (is_rtl(one[0]) && l->n && fabsf(off) < z * .35f && fabsf(along) < z * 12) same = true;
    }
    if (!same) {
        if (t->nl == t->cl) {
            t->cl = t->cl * 2 + 50;
            if (!(t->l = realloc(t->l, t->cl * sizeof(*t->l)))) abort();
        }
        t->l[t->nl++] = (struct pline){ .a = a, .ux = ux, .uy = uy };
        l = &t->l[t->nl - 1];
    }
    l->n = t->n - l->a, l->size = MAX(l->size, q->size);
}

// ---- lines ----------------------------------------------------------------------------------------------------------
struct piece {  // a run of letters while lines are being put together
    int a, n;
    float ux, uy, s0, s1, off, size;  // s: along, off: across
    int line;
};

static int by_place(const void *a, const void *b) {
    const struct pch *x = a, *y = b;
    return x->x < y->x ? -1 : x->x > y->x ? 1 : 0;
}

static void line_ready(struct ptext *t, struct pline *l) {  // from the letters: order, spaces, box
    struct pch *c = t->c + l->a;
    int n = l->n, r = 0, s = 0;
    for (int i = 0; i < n; i++) r += is_rtl(c[i].u), s += is_strong(c[i].u);
    if (r) {  // in the order they lie, then turned round where they are read from the right
        for (int i = 0; i < n; i++) {
            float along = c[i].x * l->ux + c[i].y * l->uy, off = c[i].x * -l->uy + c[i].y * l->ux;
            c[i].x = along, c[i].y = off;
        }
        qsort(c, n, sizeof(*c), by_place);
        l->rtl = r > s;
        for (int a = 0, z = n - 1; l->rtl && a < z; a++, z--) {
            struct pch x = c[a];
            c[a] = c[z], c[z] = x;
        }
        for (int i = 0; i < n;) {  // parts that run the other way
            bool other = l->rtl ? !is_rtl(c[i].u) && c[i].u != ' ' : is_rtl(c[i].u);
            if (!other) {
                i++;
                continue;
            }
            int e = i, last = i;
            for (; e < n; e++) {
                bool o = l->rtl ? !is_rtl(c[e].u) : !is_strong(c[e].u);
                if (!o) break;
                if (c[e].u != ' ' && (l->rtl || is_rtl(c[e].u))) last = e;
            }
            for (int a = i, z = last; a < z; a++, z--) {
                struct pch x = c[a];
                c[a] = c[z], c[z] = x;
            }
            i = last + 1;
        }
        for (int i = 0; i < n; i++) {
            float along = c[i].x, off = c[i].y;
            c[i].x = along * l->ux - off * l->uy, c[i].y = along * l->uy + off * l->ux;
        }
    }
    l->x0 = l->y0 = 1e9f, l->x1 = l->y1 = -1e9f;
    for (int i = 0; i < n; i++) {
        float px = l->uy, py = -l->ux, up = c[i].size * .8f, dn = -c[i].size * .22f;  // the way up
        for (int k = 0; k < 4; k++) {
            float s = k & 1 ? c[i].w : 0, v = k & 2 ? up : dn, x = c[i].x + l->ux * s + px * v,
                  y = c[i].y + l->uy * s + py * v;
            l->x0 = MIN(l->x0, x), l->x1 = MAX(l->x1, x), l->y0 = MIN(l->y0, y), l->y1 = MAX(l->y1, y);
        }
    }
}

static float away(
    const struct pch *a, const struct pch *b, const struct pline *l) {  // free room between two letters of a line
    float d = (b->x - a->x) * l->ux + (b->y - a->y) * l->uy;
    return d >= 0 ? d - a->w : -d - b->w;
}

struct ptext *pt_load(struct pdfin *d, int page, unsigned what) { return pt_load_at(d, page, 0, what, NULL); }

static bool pass_shape(void *arg, const struct prshape *s) {
    struct gather *g = arg;
    g->seen++;
    return g->also->shape(g->also->arg, s);
}

static bool pass_picture(void *arg, const struct prpic *p) {
    struct gather *g = arg;
    g->seen++;
    return g->also->picture(g->also->arg, p);
}

struct ptext *pt_load_at(struct pdfin *d, int page, int turn, unsigned what, const struct prhook *also) {
    struct ptext *t = calloc(1, sizeof(*t));
    if (!t) abort();
    struct gather g = { .t = t, .also = also };
    struct prhook h = { .arg = &g,
        .glyph = on_glyph,
        .shape = also && also->shape ? pass_shape : NULL,
        .picture = also && also->picture ? pass_picture : NULL };
    struct prjob *j = pr_begin(d, page, 1, turn, PR_BLANK | what, &h);
    t->page = page, t->w = pr_w(j), t->h = pr_h(j);
    pr_matrix(j, t->m);
    pr_rows(j, 0, pr_h(j), NULL, 0);
    pr_end(j);
    if (!t->n) return t;
    // runs on the same line that were written one by one, in any order
    int np = t->nl, *next = malloc((np + 1) * sizeof(int));
    struct piece *p = malloc((np + 1) * sizeof(*p));
    if (!next || !p) abort();
    for (int i = 0; i < np; i++) {
        const struct pline *l = &t->l[i];
        const struct pch *a = &t->c[l->a], *b = a + l->n - 1;
        float s0 = a->x * l->ux + a->y * l->uy, s1 = b->x * l->ux + b->y * l->uy + b->w;
        p[i] = (struct piece){ l->a, l->n, l->ux, l->uy, MIN(s0, s1), MAX(s0, s1), a->x * -l->uy + a->y * l->ux,
            l->size, -1 };
        next[i] = -1;
    }
    for (int i = 0; i < np; i++) {  // a run joins an earlier one that ends just before it or starts just behind it
        for (int k = i - 1; k >= 0 && k > i - 400; k--) {
            if (p[k].line >= 0 || p[k].ux * p[i].ux + p[k].uy * p[i].uy < .998f) continue;
            float z = MAX(p[i].size, p[k].size), small = MIN(p[i].size, p[k].size), off = fabsf(p[i].off - p[k].off);
            if (off > z * .3f && !(off < z * .55f && small < z * .8f)) continue;
            float gap = MAX(p[i].s0 - p[k].s1, p[k].s0 - p[i].s1);
            if (gap > z * .9f || gap < -z * .6f) continue;
            // in between must be nothing else: runs are joined to the nearest
            p[i].line = k;
            p[k].s0 = MIN(p[k].s0, p[i].s0), p[k].s1 = MAX(p[k].s1, p[i].s1), p[k].size = z;
            break;
        }
    }
    // write the letters again, line by line
    int total = t->n;
    struct pch *was = t->c;
    struct pline *old = t->l;
    t->c = NULL, t->n = t->cc = 0, t->l = NULL, t->nl = t->cl = 0;
    int *tail = malloc((np + 1) * sizeof(int));
    if (!tail) abort();
    for (int i = 0; i < np; i++) tail[i] = i;
    for (int i = 0; i < np; i++) {
        int k = p[i].line;
        if (k < 0) continue;
        while (p[k].line >= 0) k = p[k].line;
        next[tail[k]] = i, tail[k] = i;
    }
    struct pch *buf = NULL;
    int cb = 0;
    for (int i = 0; i < np; i++) {
        if (p[i].line >= 0) continue;
        int n = 0;
        for (int k = i; k >= 0; k = next[k]) n += p[k].n;
        if (n > cb && !(buf = realloc(buf, (cb = n + 100) * sizeof(*buf)))) abort();
        n = 0;
        bool mixed = next[i] >= 0;
        for (int k = i; k >= 0; k = next[k]) memcpy(buf + n, was + p[k].a, p[k].n * sizeof(*buf)), n += p[k].n;
        struct pline l = { .a = t->n, .n = n, .ux = old[i].ux, .uy = old[i].uy, .size = p[i].size };
        if (mixed) {  // sort the runs by their place, letters keep their order inside
            int m = 0, idx[64];
            float at[64];
            for (int k = i; k >= 0 && m < 64; k = next[k]) {
                const struct pch *a = was + p[k].a, *b = a + p[k].n - 1;
                idx[m] = k, at[m++] = MIN(a->x * l.ux + a->y * l.uy, b->x * l.ux + b->y * l.uy);
            }
            bool all = true;
            for (int k = i, q = 0; k >= 0; k = next[k], q++) all &= q < 64;
            if (all) {
                for (int a = 1; a < m; a++)
                    for (int b = a; b > 0 && at[b - 1] > at[b]; b--) {
                        float f = at[b];
                        int x = idx[b];
                        at[b] = at[b - 1], at[b - 1] = f, idx[b] = idx[b - 1], idx[b - 1] = x;
                    }
                n = 0;
                for (int q = 0; q < m; q++)
                    memcpy(buf + n, was + p[idx[q]].a, p[idx[q]].n * sizeof(*buf)), n += p[idx[q]].n;
            }
        }
        for (int k = 0; k < n; k++) pt_add(t, buf[k]);
        if (l.a + n > t->n) l.n = t->n - l.a;
        line_ready(t, &l);
        // spaces that nobody wrote
        int add = 0;
        struct pch *c = t->c + l.a;
        memcpy(buf, c, l.n * sizeof(*buf));
        for (int k = 1; k < l.n; k++) {
            float z = MIN(buf[k].size, buf[k - 1].size);
            if (buf[k].u != ' ' && buf[k - 1].u != ' ' && away(&buf[k - 1], &buf[k], &l) > z * .16f) add++;
        }
        if (add) {
            t->n = l.a;
            for (int k = 0; k < l.n; k++) {
                float z = k ? MIN(buf[k].size, buf[k - 1].size) : 0, gap = k ? away(&buf[k - 1], &buf[k], &l) : 0;
                if (k && buf[k].u != ' ' && buf[k - 1].u != ' ' && gap > z * .16f) {
                    struct pch s = buf[k - 1];
                    const struct pch *from = l.rtl ? &buf[k] : &buf[k - 1];
                    s.u = ' ', s.x = from->x + l.ux * from->w, s.y = from->y + l.uy * from->w, s.w = gap,
                    s.op = s.at = -1, s.flags |= PT_ADDED;
                    pt_add(t, s);
                }
                pt_add(t, buf[k]);
            }
            l.n = t->n - l.a;
        }
        if (t->nl == t->cl) {
            t->cl = t->cl * 2 + 50;
            if (!(t->l = realloc(t->l, t->cl * sizeof(*t->l)))) abort();
        }
        t->l[t->nl++] = l;
    }
    (void)total;
    free(buf), free(was), free(old), free(p), free(next), free(tail);
    // it may be kept for a while: no more than it needs
    struct pch *c = realloc(t->c, MAX(t->n, 1) * sizeof(*t->c));
    struct pline *l = realloc(t->l, MAX(t->nl, 1) * sizeof(*t->l));
    if (c) t->c = c, t->cc = MAX(t->n, 1);
    if (l) t->l = l, t->cl = MAX(t->nl, 1);
    return t;
}

void pt_free(struct ptext *t) {
    if (t) free(t->c), free(t->l), free(t->font), free(t);
}

int pt_line(const struct ptext *t, int i) {
    int a = 0, z = t->nl - 1;
    while (a < z) {
        int m = (a + z + 1) / 2;
        if (t->l[m].a <= i) a = m;
        else z = m - 1;
    }
    return a;
}

int pt_at(const struct ptext *t, float x, float y, float near) {
    int best = -1;
    float least = 1e18f;
    for (int i = 0; i < t->nl; i++) {
        const struct pline *l = &t->l[i];
        float dx = x < l->x0 ? l->x0 - x
            : x > l->x1      ? x - l->x1
                             : 0,
              dy = y < l->y0 ? l->y0 - y
            : y > l->y1      ? y - l->y1
                             : 0;
        float d = fabsf(l->uy) > .7f ? dy + dx * 3 : dx + dy * 3;  // rather the same line than the next one
        if (d < least) least = d, best = i;
    }
    if (best < 0 || least > near * (least > 0 ? 1 : 0) + (least > 0 ? 0 : 1)) return -1;
    const struct pline *l = &t->l[best];
    float s = x * l->ux + y * l->uy;
    for (int k = 0; k < l->n; k++) {
        const struct pch *c = &t->c[l->a + k];
        float m = c->x * l->ux + c->y * l->uy + c->w / 2;
        if (l->rtl ? s > m : s < m) return l->a + k;
    }
    return l->a + l->n;
}

static bool in_word(u32 c) {
    return c > 32 && c != 0xA0 && !(c < 128 && ispunct(c) && c != '_') &&
        !(c >= 0x2010 && c <= 0x2027 && c != 0x2019) && c != 0xAB && c != 0xBB;
}

void pt_word(const struct ptext *t, int i, int *a, int *b) {
    *a = *b = i;
    if (!t->n) return;
    i = CLAMP(i, 0, t->n - 1);
    const struct pline *l = &t->l[pt_line(t, i)];
    int lo = l->a, hi = l->a + l->n;
    *a = i, *b = i + 1;
    if (!in_word(t->c[i].u)) {
        if (i > lo && in_word(t->c[i - 1].u)) *a = i - 1, *b = i;
        else return;
    }
    while (*a > lo && in_word(t->c[*a - 1].u)) --*a;
    while (*b < hi && in_word(t->c[*b].u)) ++*b;
}

int pt_boxes(const struct ptext *t, int a, int b, float (*q)[8], int most) {
    int k = 0;
    if (a > b) {
        int x = a;
        a = b, b = x;
    }
    for (int i = t->nl ? pt_line(t, a) : 0; i < t->nl && k < most && t->l[i].a < b; i++) {
        const struct pline *l = &t->l[i];
        int f = MAX(a, l->a), e = MIN(b, l->a + l->n);
        if (e <= f) continue;
        float s0 = 1e18f, s1 = -1e18f, off = 0, z = 0, wide = 0;
        for (int c = f; c < e; c++) {
            const struct pch *p = &t->c[c];
            float s = p->x * l->ux + p->y * l->uy;
            s0 = MIN(s0, s), s1 = MAX(s1, s + p->w), z = MAX(z, p->size);
            if (p->w > wide || c == f) wide = p->w;
            off += p->x * -l->uy + p->y * l->ux;
        }
        off /= e - f;  // down from the base line is positive
        float up = off - z * .78f, dn = off + z * .22f;
#define PUT(n, s, o) q[k][n] = (s) * l->ux - (o) * l->uy, q[k][n + 1] = (s) * l->uy + (o) * l->ux
        PUT(0, s0, up), PUT(2, s1, up), PUT(4, s0, dn), PUT(6, s1, dn);
#undef PUT
        k++;
    }
    return k;
}

void pt_copy(const struct ptext *t, int a, int b, struct text *o) {
    if (a > b) {
        int x = a;
        a = b, b = x;
    }
    a = MAX(a, 0), b = MIN(b, t->n);
    tx_add(o, "", 0);
    for (int i = a, l = t->n && a < b ? pt_line(t, a) : 0; i < b; i++) {
        char u[8];
        if (i > a && i >= t->l[l].a + t->l[l].n) tx_add(o, "\n", 1), l++;
        u32 c = t->c[i].u;
        if (c == 0xAD && i == t->l[l].a + t->l[l].n - 1) c = '-';
        if (c == 0xA0) c = ' ';
        if (c < 32) continue;
        tx_add(o, u, utf8_put(u, c));
    }
}

// ---- searching ------------------------------------------------------------------------------------------------------
u32 fold_letter(u32 c) {
    static const char A[] =
        "aaaaaaaceeeeiiiidnooooo\0ouuuuyts"
        "aaaaaaaceeeeiiiidnooooo\0ouuuuyty"
        "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c >= 0xC0 && c < 0x180 && A[c - 0xC0]) return (u8)A[c - 0xC0];
    if (c >= 0x391 && c <= 0x3A9) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if (c == 0x2019 || c == 0x2018) return '\'';
    if (c == 0x201C || c == 0x201D) return '"';
    if (c == 0x2010 || c == 0x2011 || c == 0x2013) return '-';
    if (c == 0xA0 || c == 0x2009 || c == 0x202F) return ' ';
    return c;
}

int pt_fold(const char *s, u32 *w, int n, bool exact) {
    int k = 0;
    while (*s && k < n) {
        u32 c;
        s += utf8_get(s, &c);
        if (!exact) c = fold_letter(c);
        if (c == ' ' && (!k || w[k - 1] == ' ')) continue;
        w[k++] = c;
    }
    while (k && w[k - 1] == ' ') k--;
    return k;
}

static int match(const struct ptext *t, const u32 *w, int n, int i, int line, bool exact) {  // the end, or -1
    int k = 0;
    while (k < n) {
        const struct pline *l = &t->l[line];
        if (i >= l->a + l->n) {  // over the end of a line
            if (line + 1 >= t->nl) return -1;
            line++;
            if (w[k] == ' ') k++;
            else if (k && t->c[i - 1].u == ' ') continue;
            else return -1;
            continue;
        }
        u32 c = t->c[i].u;
        if (c < 32 || c == 0xAD) {
            i++;
            continue;
        }
        if (!exact) c = fold_letter(c);
        if (c == '-' && i == l->a + l->n - 1 && w[k] != '-' && k && line + 1 < t->nl) {  // a word was divided
            i++, line++;
            continue;
        }
        if (c == ' ' && k && w[k - 1] == ' ') {  // more than one space
            i++;
            continue;
        }
        if (c != w[k]) return -1;
        i++, k++;
    }
    return i;
}

bool pt_find(const struct ptext *t, const u32 *w, int n, int from, bool whole, bool exact, int *a, int *b) {
    if (!n) return false;
    for (int i = MAX(from, 0), l = t->n && i < t->n ? pt_line(t, i) : 0; i < t->n; i++) {
        while (l + 1 < t->nl && t->l[l + 1].a <= i) l++;
        u32 c = t->c[i].u;
        if ((exact ? c : fold_letter(c)) != w[0]) continue;
        int e = match(t, w, n, i, l, exact);
        if (e < 0) continue;
        if (whole &&
            ((i > t->l[l].a && in_word(t->c[i - 1].u)) ||
                (e < t->n && e < t->l[pt_line(t, e - 1)].a + t->l[pt_line(t, e - 1)].n && in_word(t->c[e].u))))
            continue;
        *a = i, *b = e;
        return true;
    }
    return false;
}
