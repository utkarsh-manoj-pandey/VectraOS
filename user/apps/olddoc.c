// SPDX-License-Identifier: GPL-3.0-or-later
// Word 97 to 2003 (.doc), and what Word 6 and 95 wrote. Such a file says the same things as a .docx file, with numbers
// instead of XML. So its records become the parts of a .docx file in memory, and docfmt.c reads them: styles, lists,
// tables, notes and pictures then behave the same way for both. Everything in the file may be damaged or made up.
#include "ole.h"

enum { NONE = 0xFFFFFFFF };  // of colours: not said
enum { MOST_CELLS = 64 };

struct piece {  // letters that lie together in the file; its end is the start of the next one
    u32 cp, fc;
    bool one;  // one byte for each letter
    u16 prm;
};

struct chp {  // the look of letters; colours are 0xRRGGBB
    u8 bold, italic, strike, caps, hide, under, iss, hi;
    u16 size, font;
    u32 col, shade;
    // what the letter is
    bool spec, data, ole, del, ins, sym;
    u16 symf, symc;
    u32 pic;
};

struct line {  // a border; kind 0: none
    u8 kind, w, room;
    u32 col;
};

enum { PAP_TABS = 40 };
struct pap {  // lengths in twips
    int style, jc, left, right, first, before, after, line, ilvl, ilfo, outline, itap;
    bool multi, brk, in, ttp, icell, ittp, close, rtl, autob, autoa, next, whole, lone, framed;
    int fx;  // place of its frame
    u32 shade;
    struct line b[4];
    int ntab;
    struct {
        i16 at;
        u8 how;
    } tab[PAP_TABS];
};

struct tc {
    bool joined, vjoin, vtop;
    u8 va;
    u32 shade;
    struct line b[4];
};

struct tap {  // a row of a table
    int n, gap, high, jc, top, bottom;
    bool head;
    int edge[MOST_CELLS + 1];
    struct line b[6];
    struct tc c[MOST_CELLS];
};

struct sty {
    char *name;
    int sti, kind, base;
    struct cut papx, chpx;
    u8 state;  // 1: being worked out, 2: done
    bool used;
    struct pap p;
    struct chp c;
};

struct plist {  // the paragraphs of a part of the text: a..b, b is the place of its mark
    struct pline {
        u32 a, b;
        u8 itap;
        bool cell, row, sect;
    } *p;
    int n;
};

struct field {
    int part;  // 1: what it does, 2: what it gave
    bool link, shown;
    struct str does;
};

struct odoc {
    struct ole *o;
    struct cut w, t, data;
    bool old;  // Word 6 and 95
    int cp;    // code page of texts with one byte for each letter
    struct piece *pc;
    int npc;
    struct cut *prc;
    int nprc;
    struct cut chpx, papx;  // where the pages with the looks are
    struct {
        u32 a, b;
        struct cut c;
    } lastc;
    struct sty *st;
    int nst;
    struct {
        char *name;
        int set;
    } *font;
    int nfont;
    struct arts arts;
    struct cut *draw;
    int ndraw;
    struct zipf *z;
    struct str *x, rels, more;  // what is being written; relations; names of the parts
    int nrel, nhead, depth;
    struct field f[20];
    int nf;
    struct str notes[2];
    int count[2];
    bool band, signed_;  // in a header; some notes have a sign that somebody typed
    int lost;
    struct {
        u32 at;
        struct cut b;
    } *pic;
    int npic;
};

static void esc8(struct str *o, const char *s) { xsafe(o, s, -1); }

// ---- where things are -----------------------------------------------------------------------------
static struct cut table_at(const struct odoc *x, int fib) { return part_of(x->t, g32(x->w, fib), g32(x->w, fib + 4)); }

static int piece_of(const struct odoc *x, u32 cp) {
    int a = 0, b = x->npc;
    while (b - a > 1) {
        int m = (a + b) / 2;
        if (x->pc[m].cp <= cp) a = m;
        else b = m;
    }
    return a;
}

static u32 fc_of(const struct odoc *x, u32 cp, int *piece) {
    int k = piece_of(x, cp);
    if (piece) *piece = k;
    return x->pc[k].fc + (cp - x->pc[k].cp) * (x->pc[k].one ? 1 : 2);
}

static u32 raw_at(const struct odoc *x, u32 cp) {
    if (cp >= x->pc[x->npc].cp) return 0;
    int k;
    u32 fc = fc_of(x, cp, &k);
    return x->pc[k].one ? g8(x->w, fc) : g16(x->w, fc);
}

// the page of 512 bytes with the looks at fc, and the entry in it; a, b: the part of the file that looks like that
static struct cut look_page(const struct odoc *x, struct cut plc, u32 fc, int *entry, u32 *a, u32 *b) {
    int size = x->old ? 2 : 4, n = plc.n < 4 ? 0 : (plc.n - 4) / (4 + size), lo = 0, hi = n;
    *a = fc, *b = fc + 1;
    if (!n) return (struct cut){ NULL, 0 };
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (g32(plc, 4 * m) <= fc) lo = m;
        else hi = m;
    }
    u32 pn = x->old ? g16(plc, 4 * (n + 1) + 2 * lo) : g32(plc, 4 * (n + 1) + 4 * lo) & 0x3FFFFF;
    struct cut p = part_of(x->w, (size_t)pn * 512, 512);
    int k = g8(p, 511);
    if (p.n < 512 || !k) return (struct cut){ NULL, 0 };
    lo = 0, hi = k;
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (g32(p, 4 * m) <= fc) lo = m;
        else hi = m;
    }
    *a = g32(p, 4 * lo), *b = g32(p, 4 * lo + 4), *entry = lo;
    if (fc < *a || fc >= *b) {
        *a = fc, *b = fc < *a ? *a : fc + 1;
        return (struct cut){ NULL, 0 };
    }
    return p;
}

static struct cut chpx_at(struct odoc *x, u32 fc, u32 *end) {
    if (fc >= x->lastc.a && fc < x->lastc.b) return *end = x->lastc.b, x->lastc.c;
    int i;
    u32 a, b;
    struct cut p = look_page(x, x->chpx, fc, &i, &a, &b), c = { NULL, 0 };
    if (p.n) {
        u32 at = g8(p, 4 * (g8(p, 511) + 1) + i) * 2;
        if (at) c = part_of(p, at + 1, g8(p, at));
    }
    x->lastc.a = a, x->lastc.b = b, x->lastc.c = c;
    *end = b;
    return c;
}

static struct cut papx_at(const struct odoc *x, u32 fc) {  // begins with the number of the style
    int i;
    u32 a, b;
    struct cut p = look_page(x, x->papx, fc, &i, &a, &b);
    if (!p.n) return p;
    u32 at = g8(p, 4 * (g8(p, 511) + 1) + i * (x->old ? 7 : 13)) * 2;
    if (!at) return (struct cut){ NULL, 0 };
    int n = g8(p, at) * 2;
    if (!x->old && !n) return part_of(p, at + 2, g8(p, at + 1) * 2);
    return part_of(p, at + 1, x->old ? n : n - 1);
}

// ---- properties -----------------------------------------------------------------------------------
// Word 6 had numbers of one byte for the same things; how long the values are, and what they are called now
static const struct {
    u8 no, len;  // 255: the first byte says it
    u16 now;
} OLD[] = { { 2, 2, 0x4600 }, { 3, 255, 0 }, { 4, 1, 0 }, { 5, 1, 0x2403 }, { 6, 1, 0 }, { 7, 1, 0x2405 },
    { 8, 1, 0x2406 }, { 9, 1, 0x2407 }, { 10, 1, 0 }, { 11, 1, 0 }, { 12, 255, 0xC63E }, { 13, 1, 0x260A },
    { 14, 1, 0 }, { 15, 255, 0xC60D }, { 16, 2, 0x840E }, { 17, 2, 0x840F }, { 18, 2, 0x4610 }, { 19, 2, 0x8411 },
    { 20, 4, 0x6412 }, { 21, 2, 0xA413 }, { 22, 2, 0xA414 }, { 23, 255, 0xC615 }, { 24, 1, 0x2416 }, { 25, 1, 0x2417 },
    { 26, 2, 0x8418 }, { 27, 2, 0x8419 }, { 28, 2, 0x841A }, { 29, 1, 0 }, { 30, 2, 0 }, { 31, 2, 0 }, { 32, 2, 0 },
    { 33, 2, 0 }, { 34, 2, 0 }, { 35, 2, 0 }, { 36, 2, 0 }, { 37, 1, 0 }, { 38, 2, 0x6424 }, { 39, 2, 0x6425 },
    { 40, 2, 0x6426 }, { 41, 2, 0x6427 }, { 42, 2, 0 }, { 43, 2, 0 }, { 44, 1, 0 }, { 45, 2, 0 }, { 46, 2, 0 },
    { 47, 2, 0x442D }, { 48, 2, 0 }, { 49, 2, 0 }, { 50, 1, 0 }, { 51, 1, 0x2431 }, { 52, 255, 0 }, { 65, 1, 0x0800 },
    { 66, 1, 0x0801 }, { 67, 1, 0 }, { 68, 255, 0x6A03 }, { 69, 2, 0 }, { 70, 4, 0 }, { 71, 1, 0x0806 }, { 72, 2, 0 },
    { 73, 3, 0 }, { 74, 255, 0x6A09 }, { 75, 1, 0x080A }, { 76, 1, 0 }, { 77, 1, 0x2A0C }, { 80, 2, 0x4A30 },
    { 81, 255, 0 }, { 82, 255, 0 }, { 83, 0, 0x2A33 }, { 85, 1, 0x0835 }, { 86, 1, 0x0836 }, { 87, 1, 0x0837 },
    { 88, 1, 0 }, { 89, 1, 0 }, { 90, 1, 0 }, { 91, 1, 0x083B }, { 92, 1, 0x083C }, { 93, 2, 0x4A4F },
    { 94, 1, 0x2A3E }, { 95, 3, 0 }, { 96, 2, 0 }, { 97, 2, 0 }, { 98, 1, 0x2A42 }, { 99, 2, 0x4A43 }, { 100, 1, 0 },
    { 101, 2, 0 }, { 102, 1, 0 }, { 103, 255, 0 }, { 104, 1, 0x2A48 }, { 105, 255, 0 }, { 106, 255, 0 }, { 107, 2, 0 },
    { 108, 255, 0 }, { 109, 2, 0 }, { 110, 2, 0 }, { 117, 1, 0x0855 }, { 118, 1, 0x0856 }, { 131, 1, 0 }, { 132, 1, 0 },
    { 133, 255, 0 }, { 134, 2, 0 }, { 135, 255, 0 }, { 136, 3, 0 }, { 137, 3, 0 }, { 138, 1, 0 }, { 139, 1, 0 },
    { 140, 2, 0 }, { 141, 2, 0 }, { 142, 1, 0x3009 }, { 143, 1, 0x300A }, { 144, 2, 0x500B }, { 145, 2, 0 },
    { 146, 1, 0 }, { 147, 1, 0 }, { 148, 2, 0 }, { 149, 2, 0 }, { 150, 1, 0 }, { 151, 1, 0 }, { 152, 1, 0 },
    { 153, 1, 0x3014 }, { 154, 2, 0 }, { 155, 2, 0 }, { 156, 2, 0xB017 }, { 157, 2, 0xB018 }, { 158, 1, 0 },
    { 159, 1, 0 }, { 160, 2, 0 }, { 161, 2, 0 }, { 162, 1, 0x301D }, { 164, 2, 0xB01F }, { 165, 2, 0xB020 },
    { 166, 2, 0xB021 }, { 167, 2, 0xB022 }, { 168, 2, 0x9023 }, { 169, 2, 0x9024 }, { 170, 2, 0 }, { 171, 2, 0 },
    { 182, 2, 0x5400 }, { 183, 2, 0x9601 }, { 184, 2, 0x9602 }, { 185, 1, 0 }, { 186, 1, 0x3404 }, { 187, 12, 0xD605 },
    { 188, 255, 0 }, { 189, 2, 0x9407 }, { 190, 255, 0xD608 }, { 191, 255, 0xD609 }, { 192, 4, 0 }, { 193, 5, 0 },
    { 194, 4, 0x7621 }, { 195, 2, 0x5622 }, { 196, 4, 0x7623 }, { 197, 2, 0x5624 }, { 198, 2, 0 }, { 199, 5, 0 },
    { 200, 4, 0 } };

static bool sprm_next(const struct odoc *x, struct cut *c, int *op, struct cut *arg) {
    size_t at = 2, n;
    if (x->old) {
        int k = g8(*c, 0), i = 0;
        if (!c->n || !k) return false;
        while (i < LEN(OLD) && OLD[i].no != k) i++;
        if (i == LEN(OLD)) return false;  // nobody knows how long it is
        at = 1, n = OLD[i].len;
        *op = OLD[i].now ? OLD[i].now : 1;
        if (k == 190) n = g16(*c, 1) - 1, at = 3;
        else if (k == 23 && g8(*c, 1) == 255) {
            int d = g8(*c, 2);
            n = 2 + 4 * d + 3 * g8(*c, 3 + 4 * d), at = 2;
        } else if (n == 255) n = g8(*c, 1), at = 2;
    } else {
        if (c->n < 2) return false;
        static const u8 N[] = { 1, 1, 2, 4, 2, 2, 0, 3 };
        int k = *op = g16(*c, 0);
        if (k >> 13 != 6) n = N[k >> 13];
        else if (k == 0xD608) n = g16(*c, 2) - 1, at = 4;
        else if (k == 0xC615 && g8(*c, 2) == 255) {
            int d = g8(*c, 3);
            n = 2 + 4 * d + 3 * g8(*c, 4 + 4 * d), at = 3;
        } else n = g8(*c, 2), at = 3;
    }
    if (n > 60000) n = 0;
    *arg = part_of(*c, at, n);
    if (n > arg->n) return false;  // cut off
    *c = part_of(*c, at + n, SIZE_MAX);
    return true;
}

static const u32 ICO[17] = { NONE, 0, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0xFFFF00, 0xFFFFFF, 0x000080,
    0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0 };

static u32 colorref(struct cut c, size_t at) {
    return g8(c, at + 3) ? NONE : g8(c, at) << 16 | g8(c, at + 1) << 8 | g8(c, at + 2);
}

static u32 pattern(u32 fore, u32 back, int kind) {  // a shade as one colour
    static const u8 P[] = { 0, 100, 5, 10, 20, 25, 30, 40, 50, 60, 70, 75, 80, 90 },
                    Q[] = { 2, 7, 12, 15, 17, 22, 27, 32, 35, 37, 42, 45, 47, 52, 55, 57, 62, 65, 67, 72, 77, 82, 85,
                        87, 92, 95, 97, 97 };
    int p = kind < LEN(P) ? P[kind] : kind >= 35 && kind < 35 + LEN(Q) ? Q[kind - 35] : kind == 0xFFFF ? 0 : 35;
    if (!p) return back;
    if (back == NONE) back = 0xFFFFFF;
    if (fore == NONE) fore = 0;
    u32 o = 0;
    for (int s = 0; s < 24; s += 8) o |= (((fore >> s & 255) * p + (back >> s & 255) * (100 - p)) / 100) << s;
    return o;
}

static u32 shd80(u32 v) {
    return v == 0xFFFF ? NONE : pattern(ICO[MIN(v & 31, 16)], ICO[MIN(v >> 5 & 31, 16)], v >> 10);
}

static u32 shd(struct cut c, size_t at) { return pattern(colorref(c, at), colorref(c, at + 4), g16(c, at + 8)); }

static struct line brc80(const struct odoc *x, struct cut c, size_t at) {
    if (x->old) {  // dxpLineWidth 3 bits, brcType 2, shadow, ico 5
        u32 v = g16(c, at);
        return (struct line){ v >> 3 & 3 ? (v >> 3 & 3) == 3 ? 3
                    : (v & 7) > 5                            ? 6
                                                             : 1
                                         : 0,
            (v & 7) * 6, v >> 11, ICO[MIN(v >> 6 & 31, 16)] };
    }
    u32 v = g32(c, at);
    return v == NONE ? (struct line){ 0 }
                     : (struct line){ v >> 8 & 255, v & 255, v >> 24 & 31, ICO[MIN(v >> 16 & 255, 16)] };
}

static struct line brc(struct cut c, size_t at) {
    return g8(c, at + 5) == 255 ? (struct line){ 0 }
                                : (struct line){ g8(c, at + 5), g8(c, at + 4), g8(c, at + 6) & 31, colorref(c, at) };
}

static void tab_do(struct pap *p, int at, int how) {  // how -1: takes it away
    int k = 0;
    for (int i = 0; i < p->ntab; i++)
        if (abs(p->tab[i].at - at) > (how < 0 ? 25 : 0)) p->tab[k++] = p->tab[i];
    p->ntab = k;
    if (how < 0 || k >= PAP_TABS) return;
    while (k > 0 && p->tab[k - 1].at > at) p->tab[k] = p->tab[k - 1], k--;
    p->tab[k].at = at, p->tab[k].how = how;
    p->ntab++;
}

static struct cut far_list(const struct odoc *x, struct cut a) {  // a list of properties that is too long for its place
    struct cut q = part_of(x->data, g32(a, 0), SIZE_MAX);
    return part_of(q, 2, g16(q, 0));
}

static void pap_do(const struct odoc *x, struct pap *p, struct cut c, int depth) {
    int op;
    struct cut a;
    while (sprm_next(x, &c, &op, &a)) {
        int v = g16s(a, 0), b = g8(a, 0);
        switch (op) {
        case 0x2403: p->jc = p->rtl && b < 3 && b != 1 ? b ? 0 : 2 : b; break;
        case 0x2461: p->jc = b; break;
        case 0x2441: p->rtl = b; break;
        case 0x2407: p->brk = b; break;
        case 0x2406: p->next = b; break;
        case 0x2405: p->whole = b; break;
        case 0x2431: p->lone = !b; break;
        case 0x8418: p->fx = v, p->framed = true; break;
        case 0x8419:
        case 0x841A: p->framed |= v != 0; break;
        case 0x260A: p->ilvl = b; break;
        case 0x460B: p->ilfo = v; break;
        case 0x840E:
        case 0x845D: p->right = v; break;
        case 0x840F:
        case 0x845E: p->left = v; break;
        case 0x4610:
        case 0x465F: p->left = MAX(0, p->left + v); break;
        case 0x8411:
        case 0x8460: p->first = v; break;
        case 0x6412: p->line = v, p->multi = g16(a, 2); break;
        case 0xA413: p->before = v, p->autob = false; break;
        case 0xA414: p->after = v, p->autoa = false; break;
        case 0x245B: p->autob = b; break;
        case 0x245C: p->autoa = b; break;
        case 0x246D: p->close = b; break;
        case 0x2416: p->in = b, p->itap = b ? MAX(p->itap, 1) : 0; break;
        case 0x2417: p->ttp = b; break;
        case 0x6649: p->itap = g32s(a, 0), p->in = p->itap > 0; break;
        case 0x664A: p->itap = MAX(0, p->itap + g32s(a, 0)); break;
        case 0x244B: p->icell = b; break;
        case 0x244C: p->ittp = b; break;
        case 0x2640: p->outline = b; break;
        case 0x442D: p->shade = shd80(g16(a, 0)); break;
        case 0xC64D: p->shade = shd(a, 0); break;
        case 0x6424:
        case 0x6425:
        case 0x6426:
        case 0x6427: p->b[op - 0x6424] = brc80(x, a, 0); break;
        case 0xC64E:
        case 0xC64F:
        case 0xC650:
        case 0xC651: p->b[op - 0xC64E] = brc(a, 0); break;
        case 0xC60D:
        case 0xC615: {
            int n = g8(a, 0), at = 1 + (op == 0xC615 ? 4 : 2) * n, m = g8(a, at);
            for (int i = 0; i < n; i++) tab_do(p, g16s(a, 1 + 2 * i), -1);
            for (int i = 0; i < m && at + 1 + 2 * m + i < (int)a.n; i++) {
                int how = g8(a, at + 1 + 2 * m + i);
                if ((how & 7) != 4) tab_do(p, g16s(a, at + 1 + 2 * i), how & 63);
            }
            break;
        }
        case 0x6645:
        case 0x6646:
            if (depth < 3) pap_do(x, p, far_list(x, a), depth + 1);
            break;
        }
    }
    p->itap = CLAMP(p->itap, 0, 9);
}

static struct sty *style_at(struct odoc *x, int i, int kind);

static void flip(u8 *v, int b, u8 style) { *v = b == 0x80 ? style : b == 0x81 ? !style : b != 0; }

// st: the look that the styles alone give, for "the opposite of the style"
static void chp_do(struct odoc *x, struct chp *p, const struct chp *st, struct cut c) {
    int op;
    struct cut a;
    struct chp own = *st;
    while (sprm_next(x, &c, &op, &a)) {
        int v = g16(a, 0), b = g8(a, 0);
        switch (op) {
        case 0x4A30: {
            const struct sty *s = style_at(x, v, 2);
            if (!s) break;
            struct cut l = s->chpx;
            struct chp none = *st;
            // the styles below it first
            const struct sty *up[12];
            int n = 0;
            for (const struct sty *q = s; q && n < 12; q = q->base == 0xFFF ? NULL : style_at(x, q->base, 2))
                up[n++] = q;
            while (n-- > 0) {
                l = up[n]->chpx;
                int o2;
                struct cut a2;
                bool has = false;
                for (struct cut t = l; sprm_next(x, &t, &o2, &a2);) has |= o2 == 0x4A30;
                if (!has) chp_do(x, p, &none, l), chp_do(x, &own, &none, l);
            }
            break;
        }
        case 0x2A33: {
            struct chp q = own;
            q.spec = p->spec, q.data = p->data, q.ole = p->ole, q.pic = p->pic, q.sym = p->sym, q.symf = p->symf,
            q.symc = p->symc;
            *p = q;
            break;
        }
        case 0x0835: flip(&p->bold, b, own.bold); break;
        case 0x0836: flip(&p->italic, b, own.italic); break;
        case 0x0837: flip(&p->strike, b, own.strike); break;
        case 0x2A53: p->strike = b != 0; break;
        case 0x083B: flip(&p->caps, b, own.caps); break;
        case 0x083C: flip(&p->hide, b, own.hide); break;
        case 0x2A3E: p->under = b && b != 5; break;
        case 0x4A43: p->size = CLAMP(v, 2, 3276); break;
        case 0x2A48: p->iss = b; break;
        case 0x2A0C: p->hi = MIN(b, 16); break;
        case 0x2A42: p->col = ICO[MIN(b, 16)]; break;
        case 0x6870: p->col = colorref(a, 0); break;
        case 0x4866: p->shade = shd80(v); break;
        case 0xCA71: p->shade = shd(a, 0); break;
        case 0x4A4F: p->font = v; break;
        case 0x0855: p->spec = b; break;
        case 0x0806: p->data = b; break;
        case 0x080A: p->ole = b; break;
        case 0x6A03: p->pic = x->old ? g32(a, 0) : g32(a, 0), p->spec = true, p->ole = false; break;
        case 0x6A09: p->sym = true, p->symf = v, p->symc = x->old ? g8(a, 2) : g16(a, 2); break;
        case 0x0800: p->del = b; break;
        case 0x0801: p->ins = b; break;
        }
    }
}

// changes that a quick save has noted for a whole piece; what: 1 letters, 2 paragraphs
static struct cut quick(const struct odoc *x, int piece, u8 own[4]) {
    u32 v = x->pc[piece].prm;
    if (!v || x->old) return (struct cut){ NULL, 0 };
    if (v & 1) return (int)(v >> 1) < x->nprc ? x->prc[v >> 1] : (struct cut){ NULL, 0 };
    static const struct {
        u8 k;
        u16 op;
    } S[] = { { 0x05, 0x2403 }, { 0x07, 0x2405 }, { 0x08, 0x2406 }, { 0x09, 0x2407 }, { 0x33, 0x2431 },
        { 0x0C, 0x260A }, { 0x18, 0x2416 }, { 0x19, 0x2417 }, { 0x41, 0x0800 }, { 0x42, 0x0801 }, { 0x4D, 0x2A0C },
        { 0x53, 0x2A33 }, { 0x55, 0x0835 }, { 0x56, 0x0836 }, { 0x57, 0x0837 }, { 0x5B, 0x083B }, { 0x5C, 0x083C },
        { 0x5E, 0x2A3E }, { 0x62, 0x2A42 }, { 0x68, 0x2A48 }, { 0x73, 0x2A53 }, { 0x75, 0x0855 } };
    for (int i = 0; i < LEN(S); i++)
        if (S[i].k == (v >> 1 & 127)) {
            own[0] = S[i].op, own[1] = S[i].op >> 8, own[2] = v >> 8;
            return (struct cut){ own, 3 };
        }
    return (struct cut){ NULL, 0 };
}

// ---- styles ---------------------------------------------------------------------------------------
static struct sty *style_at(struct odoc *x, int i, int kind) {
    return i >= 0 && i < x->nst && x->st[i].kind == kind ? &x->st[i] : NULL;
}

static const struct chp PLAIN = { .size = 20, .col = NONE, .shade = NONE };

static struct sty *para_style(struct odoc *x, int i) {  // worked out with everything below it
    struct sty *s = style_at(x, i, 1);
    if (!s && !(s = style_at(x, 0, 1))) {
        static struct sty none;
        none = (struct sty){
            .kind = 1, .state = 2, .p = { .line = 240, .multi = true, .outline = 9, .shade = NONE }, .c = PLAIN
        };
        return &none;
    }
    if (s->state) return s;
    s->state = 1;
    struct sty *b = s->base != 0xFFF && s->base != i ? style_at(x, s->base, 1) : NULL;
    if (b && b->state != 1) b = para_style(x, s->base);
    if (b && b->state == 2) s->p = b->p, s->c = b->c;
    else s->p = (struct pap){ .line = 240, .multi = true, .outline = 9, .shade = NONE }, s->c = PLAIN;
    pap_do(x, &s->p, part_of(s->papx, 2, SIZE_MAX), 0);
    struct chp was = s->c;
    chp_do(x, &s->c, &was, s->chpx);
    s->p.itap = 0, s->p.in = s->p.ttp = false;
    if (s->sti >= 1 && s->sti <= 9 && s->p.outline == 9) s->p.outline = s->sti - 1;
    s->state = 2;
    return s;
}

static void styles_in(struct odoc *x, struct cut c) {
    int head = g16(c, 0), n = MIN(g16(c, 2), 4000), base = MAX(g16(c, 4), x->old ? 8 : 10);
    x->st = calloc(n + 1, sizeof(*x->st));
    size_t at = 2 + head;
    for (; x->nst < n && at + 2 <= c.n; x->nst++) {
        int len = g16(c, at);
        struct cut q = part_of(c, at + 2, len);
        struct sty *s = &x->st[x->nst];
        at += 2 + len;
        if (q.n < 8) continue;
        s->sti = g16(q, 0) & 0xFFF, s->kind = g16(q, 2) & 15, s->base = g16(q, 2) >> 4;
        int upx = g16(q, 4) & 15;
        size_t p = base;
        if (x->old) {
            int l = g8(q, p);
            s->name = cp_text(x->cp, part_of(q, p + 1, l).b, part_of(q, p + 1, l).n);
            p += l + 2;
        } else {
            int l = g16(q, p);
            s->name = u16_text(q, p + 2, MIN(l, 250));
            p += 2 + 2 * l + 2;
        }
        char *comma = strchr(s->name, ',');  // other names for it
        if (comma && comma > s->name) *comma = 0;
        for (int u = 0; u < upx && u < 3; u++) {
            p += p & 1;
            int l = g16(q, p);
            struct cut v = part_of(q, p + 2, l);
            p += 2 + l;
            if (s->kind == 1 && !u) s->papx = v;
            else if ((s->kind == 1 && u == 1) || (s->kind == 2 && !u)) s->chpx = v;
        }
    }
}

static void fonts_in(struct odoc *x, struct cut c) {
    int n = x->old ? 500 : MIN(g16(c, 0), 2000);
    size_t at = x->old ? 2 : 4;
    x->font = calloc(n + 1, sizeof(*x->font));
    for (; x->nfont < n && at < c.n; x->nfont++) {
        int len = g8(c, at) + 1;
        struct cut q = part_of(c, at, len);
        x->font[x->nfont].set = g8(q, 4);
        struct cut s = part_of(q, 6, SIZE_MAX);
        x->font[x->nfont].name =
            x->old ? cp_text(x->cp, s.b, s.n ? strnlen((const char *)s.b, s.n) : 0) : u16_text(q, 40, 64);
        at += len;
    }
}

static const char *font_name(const struct odoc *x, int i) {
    const char *s = i < x->nfont ? x->font[i].name : NULL;
    return s && *s ? s : "Times New Roman";
}

// ---- writing: looks -------------------------------------------------------------------------------
static void out(struct odoc *x, const char *f, ...) __attribute__((format(printf, 2, 3)));
static void out(struct odoc *x, const char *f, ...) {
    char t[1024];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(t, sizeof(t), f, a);
    va_end(a);
    put(x->x, t, MIN(n, (int)sizeof(t) - 1));
}

static const char *hex6(u32 c) { return c == NONE ? "auto" : sfmt("%06X", c & 0xFFFFFF); }

static void rpr_out(
    struct odoc *x, const struct chp *a, const struct chp *b) {  // what differs from b; NULL: everything
    static const struct chp none = { .size = 0,
        .font = 0xFFFF,
        .col = 1,
        .shade = 1,
        .hi = 0,
        .under = 9,
        .iss = 9,
        .bold = 9,
        .italic = 9,
        .strike = 9,
        .caps = 9,
        .hide = 9 };
    if (!b) b = &none;
    size_t at = x->x->n;
    out(x, "<w:rPr>");
    size_t from = x->x->n;
    if (a->font != b->font) {
        out(x, "<w:rFonts w:ascii=\"");
        esc8(x->x, font_name(x, a->font));
        out(x, "\" w:hAnsi=\"");
        esc8(x->x, font_name(x, a->font));
        out(x, "\"/>");
    }
#define SWITCH(field, tag)                                  \
    if (a->field != b->field && !(b == &none && !a->field)) \
    out(x, a->field ? "<w:" tag "/>" : "<w:" tag " w:val=\"0\"/>")
    SWITCH(bold, "b");
    SWITCH(italic, "i");
    SWITCH(caps, "caps");
    SWITCH(strike, "strike");
    SWITCH(hide, "vanish");
#undef SWITCH
    if (a->col != b->col) out(x, "<w:color w:val=\"%s\"/>", hex6(a->col));
    if (a->size != b->size) out(x, "<w:sz w:val=\"%d\"/>", a->size);
    static const char *const HI[] = { "none", "black", "blue", "cyan", "green", "magenta", "red", "yellow", "white",
        "darkBlue", "darkCyan", "darkGreen", "darkMagenta", "darkRed", "darkYellow", "darkGray", "lightGray" };
    if (a->hi != b->hi) out(x, "<w:highlight w:val=\"%s\"/>", HI[a->hi]);
    if (a->under != b->under && !(b == &none && !a->under)) out(x, "<w:u w:val=\"%s\"/>", a->under ? "single" : "none");
    if (a->shade != b->shade && !(b == &none && a->shade == NONE))
        out(x, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", hex6(a->shade));
    if (a->iss != b->iss && !(b == &none && !a->iss))
        out(x, "<w:vertAlign w:val=\"%s\"/>", a->iss == 1 ? "superscript" : a->iss == 2 ? "subscript" : "baseline");
    if (x->x->n == from) x->x->n = at;
    else out(x, "</w:rPr>");
}

static void line_out(struct odoc *x, const char *tag, const struct line *l) {
    if (!l->kind) return;
    out(x, "<w:%s w:val=\"%s\" w:sz=\"%d\" w:space=\"%d\" w:color=\"%s\"/>", tag,
        l->kind == 3                        ? "double"
            : l->kind == 6                  ? "dotted"
            : l->kind == 7 || l->kind == 22 ? "dashed"
                                            : "single",
        MAX((int)l->w, 2), l->room, hex6(l->col));
}

static const char *const JC[] = { "left", "center", "right", "both", "distribute", "both" };

static void ppr_out(struct odoc *x, const struct pap *a, const struct pap *b,
    bool list) {  // the inside of w:pPr; list: numbers belong to it
    static const struct pap none = { .line = 240, .multi = true, .outline = 9, .shade = NONE };
    if (!b) b = &none;
    static const char *const SW[] = { " w:val=\"0\"", "" };
    if (a->next != b->next) out(x, "<w:keepNext%s/>", SW[a->next]);
    if (a->whole != b->whole) out(x, "<w:keepLines%s/>", SW[a->whole]);
    if (a->brk != b->brk) out(x, "<w:pageBreakBefore%s/>", SW[a->brk]);
    if (a->framed) {  // -4 center, -8 right, -12 inside, -16 outside
        if (a->fx > 0) out(x, "<w:framePr w:hAnchor=\"text\" w:x=\"%d\"/>", a->fx);
        else
            out(x, "<w:framePr w:hAnchor=\"text\" w:xAlign=\"%s\"/>",
                a->fx == -4        ? "center"
                    : a->fx == -8  ? "right"
                    : a->fx == -16 ? "outside"
                    : a->fx == -12 ? "inside"
                                   : "left");
    }
    if (a->lone != b->lone) out(x, "<w:widowControl%s/>", SW[!a->lone]);
    if (list && (a->ilfo != b->ilfo || (a->ilfo && a->ilvl != b->ilvl)))
        out(x, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", CLAMP(a->ilvl, 0, 8),
            a->ilfo > 0 && a->ilfo < 0x7FF ? a->ilfo : 0);
    if (memcmp(a->b, b->b, sizeof(a->b))) {
        static const char *const S[] = { "top", "left", "bottom", "right" };
        out(x, "<w:pBdr>");
        for (int i = 0; i < 4; i++) line_out(x, S[i], &a->b[i]);
        out(x, "</w:pBdr>");
    }
    if (a->shade != b->shade) out(x, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", hex6(a->shade));
    bool same = a->ntab == b->ntab;
    for (int i = 0; i < a->ntab && same; i++) same = a->tab[i].at == b->tab[i].at && a->tab[i].how == b->tab[i].how;
    if (!same) {
        static const char *const H[] = { "left", "center", "right", "decimal", "bar", "left", "left", "left" },
                                 *const L[] = { "none", "dot", "hyphen", "underscore", "heavy", "middleDot", "none",
                                     "none" };
        out(x, "<w:tabs>");
        for (int i = 0; i < b->ntab; i++) {
            bool in = false;
            for (int k = 0; k < a->ntab; k++) in |= a->tab[k].at == b->tab[i].at;
            if (!in) out(x, "<w:tab w:val=\"clear\" w:pos=\"%d\"/>", b->tab[i].at);
        }
        for (int i = 0; i < a->ntab; i++)
            out(x, "<w:tab w:val=\"%s\" w:leader=\"%s\" w:pos=\"%d\"/>", H[a->tab[i].how & 7],
                L[a->tab[i].how >> 3 & 7], a->tab[i].at);
        out(x, "</w:tabs>");
    }
    int ab = a->autob ? 280 : a->before, aa = a->autoa ? 280 : a->after, bb = b->autob ? 280 : b->before,
        ba = b->autoa ? 280 : b->after;
    if (ab != bb || aa != ba || a->line != b->line || a->multi != b->multi)
        out(x, "<w:spacing w:before=\"%d\" w:after=\"%d\" w:line=\"%d\" w:lineRule=\"%s\"/>", MAX(ab, 0), MAX(aa, 0),
            a->line ? abs(a->line) : 240,
            a->multi || !a->line ? "auto"
                : a->line < 0    ? "exact"
                                 : "atLeast");
    if (a->left != b->left || a->right != b->right || a->first != b->first)
        out(x, "<w:ind w:left=\"%d\" w:right=\"%d\" w:%s=\"%d\"/>", a->left, a->right,
            a->first < 0 ? "hanging" : "firstLine", abs(a->first));
    if (a->close != b->close) out(x, "<w:contextualSpacing%s/>", SW[a->close]);
    if (a->jc != b->jc) out(x, "<w:jc w:val=\"%s\"/>", JC[CLAMP(a->jc, 0, 5)]);
    if (a->outline != b->outline) out(x, "<w:outlineLvl w:val=\"%d\"/>", CLAMP(a->outline, 0, 9));
}

// ---- writing: text --------------------------------------------------------------------------------
static struct chp chp_at(struct odoc *x, u32 cp, const struct chp *base, u32 *n) {  // n: so many letters look like that
    int k;
    u32 fc = fc_of(x, cp, &k), fe;
    const struct piece *q = &x->pc[k];
    struct cut l = chpx_at(x, fc, &fe);
    struct chp c = *base;
    chp_do(x, &c, base, l);
    u8 own[4];
    struct cut m = quick(x, k, own);
    if (m.n) chp_do(x, &c, base, m);
    u32 some = q->one ? fe - fc : (fe - fc + 1) / 2;
    *n = MAX(1, MIN(some, q[1].cp - cp));
    return c;
}

static int rel_add(struct odoc *x, const char *target, const char *type) {
    putf(&x->rels,
        "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/%s\" Target=\"%s\"/>",
        ++x->nrel, type, target);
    return x->nrel;
}

static void blocks(struct odoc *x, const struct plist *l, int from, int to, int depth);
static struct plist paras(struct odoc *x, u32 from, u32 to, bool sections);
static void sect_out(struct odoc *x, u32 cp);

static u8 *pic_make(void *arg, int i, size_t *n) {
    struct odoc *x = arg;
    char ext[8];
    return x->pic[i].at ? art_at(&x->arts, x->pic[i].at, n, ext) : art_file(x->pic[i].b, n, ext);
}

static int pic_rel(
    struct odoc *x, u32 no, struct cut b, const char *ext) {  // no: in the store of all pictures, 0: at b
    for (int i = 0; i < x->npic; i++)
        if (no && x->pic[i].at == no) return i + 1;
    x->pic = realloc(x->pic, (x->npic + 1) * sizeof(*x->pic));
    x->pic[x->npic].at = no, x->pic[x->npic].b = b;
    char t[60];
    snprintf(t, sizeof(t), "media/image%d.%s", ++x->npic, ext);
    zip_lazy(x->z, sfmt("word/%s", t), pic_make, x, x->npic - 1);
    // the pictures have the first numbers of all relations: they are written first, see the end
    return x->npic;
}

static void pic_out(struct odoc *x, int pic, double w, double h) {  // points
    out(x,
        "<w:drawing><wp:inline><wp:extent cx=\"%.0f\" cy=\"%.0f\"/><wp:docPr id=\"%d\" name=\"p%d\"/><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"p%d\"/><pic:cNvPicPr/></pic:nvPicPr>",
        w * 12700, h * 12700, pic, pic, pic, pic);
    out(x,
        "<pic:blipFill><a:blip r:embed=\"rIdp%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%.0f\" cy=\"%.0f\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing>",
        pic, w * 12700, h * 12700);
}

static bool store_ext(const struct odoc *x, u32 no, char ext[8]) { return art_name(&x->arts, no, ext); }

static void picture(struct odoc *x, u32 at) {  // a picture in the line
    struct cut p = part_of(x->data, at, SIZE_MAX);
    p = part_of(p, 0, g32(p, 0));
    size_t head = g16(p, 4);
    int mm = g16(p, 6);
    double w = g16s(p, 28) / 20.0 * g16(p, 32) / 1000, h = g16s(p, 30) / 20.0 * g16(p, 34) / 1000;
    if (p.n < 68 || head < 0x2C) return;
    if (mm == 0x66) head += 1 + g8(p, head);
    struct cut c = part_of(p, head, SIZE_MAX), q;
    struct orec r;
    char ext[8];
    if (mm == 0x64 || mm == 0x66)
        while (q = c, orec_next(&c, &r))
            if (r.type >= 0xF007 && r.type != 0xF00A && r.type != 0xF00B && art_ext(q, ext)) {
                q.n -= c.n;
                pic_out(x, pic_rel(x, 0, q, ext), w, h);
                return;
            }
    x->lost |= LOST_SHAPES;
}

// ---- drawings
static struct props shape_props(struct cut c, int type) {
    struct orec r;
    if (!orec_find(c, type, &r)) return (struct props){ 0 };
    return (struct props){ r.c, r.inst };
}

static bool shape_id(const struct orec *s, u32 id) {
    struct orec r = *s, q;
    if (r.type == 0xF003 && !orec_find(r.c, 0xF004, &r)) return false;
    return orec_find(r.c, 0xF00A, &q) && g32(q.c, 0) == id;
}

static bool shape_find(const struct odoc *x, u32 id, struct orec *o) {
    for (int i = 0; i < x->ndraw; i++) {
        struct orec g;
        if (!orec_find(x->draw[i], 0xF003, &g)) continue;
        struct cut c = g.c;
        while (orec_next(&c, o))
            if ((o->type == 0xF004 || o->type == 0xF003) && shape_id(o, id)) return true;
    }
    return false;
}

static void story(struct odoc *x, u32 from, u32 to) {  // the paragraphs of a box, a note, a header
    struct plist l = paras(x, from, to, false);
    struct field was[LEN(x->f)];
    int nf = x->nf;
    memcpy(was, x->f, sizeof(was));
    x->nf = 0;
    memset(x->f, 0, sizeof(x->f));
    blocks(x, &l, 0, l.n, 0);
    for (int i = 0; i < LEN(x->f); i++) free(x->f[i].does.b);
    memcpy(x->f, was, sizeof(was));
    x->nf = nf;
    free(l.p);
}

static u32 part_start(const struct odoc *x,
    int part) {  // 0 text, 1 footnotes, 2 headers, 3 (macros), 4 comments, 5 endnotes, 6 boxes, 7 boxes of headers
    u32 at = 0;
    for (int i = 0; i < part; i++) at += g32(x->w, (x->old ? 0x34 : 0x4C) + 4 * i);
    return at;
}

static bool box(struct odoc *x, u32 no) {  // the text of box no from 1; false: there is none
    struct cut c = table_at(x, x->band ? 0x26A : 0x25A);
    int n = c.n < 26 ? 0 : (c.n - 4) / 26;
    if (x->old || !no || (int)no > n) return false;
    u32 base = part_start(x, x->band ? 7 : 6), a = base + g32(c, 4 * (no - 1)), b = base + g32(c, 4 * no);
    if (b <= a + 1) return false;
    out(x, "<w:pict><v:shape><v:textbox><w:txbxContent>");
    story(x, a, b);
    out(x, "</w:txbxContent></v:textbox></v:shape></w:pict>");
    return true;
}

// w, h: how large it is; the shape or the group
static void shape_out(struct odoc *x, const struct orec *s, double w, double h, int depth) {
    if (depth > 8) return;
    struct orec r, q;
    if (s->type == 0xF003) {
        struct cut c = s->c;
        double gw = 0, gh = 0;
        for (int i = 0; orec_next(&c, &r) && i < 2000; i++) {
            struct orec in = r;
            if (r.type == 0xF003 && !orec_find(r.c, 0xF004, &in)) continue;
            if (!i) {  // the frame: which numbers the places in it have
                if (orec_find(in.c, 0xF009, &q))
                    gw = fabs((double)g32s(q.c, 8) - g32s(q.c, 0)), gh = fabs((double)g32s(q.c, 12) - g32s(q.c, 4));
                continue;
            }
            double kw = w, kh = h;
            if (orec_find(in.c, 0xF00F, &q) && gw > 0 && gh > 0)
                kw = fabs((double)g32s(q.c, 8) - g32s(q.c, 0)) / gw * w,
                kh = fabs((double)g32s(q.c, 12) - g32s(q.c, 4)) / gh * h;
            shape_out(x, &r, kw, kh, depth + 1);
        }
        return;
    }
    struct props p = shape_props(s->c, 0xF00B);
    u32 v;
    char ext[8];
    if (prop_get(&p, 0x104, &v) && v && store_ext(x, v, ext)) {
        pic_out(x, pic_rel(x, v, (struct cut){ NULL, 0 }, ext), MIN(w, 2000), MIN(h, 2000));
        return;
    }
    struct cut t = prop_data(&p, 0xC0);
    if (t.n > 2) {  // letters as a picture: at least what they say
        char *s8 = u16_text(t, 0, t.n / 2);
        u32 size = 36 << 16;
        prop_get(&p, 0xC3, &size);
        out(x, "<w:pict><v:shape><v:textbox><w:txbxContent>");
        for (char *a = s8; *a;) {
            int n = strcspn(a, "\r\n");
            char keep = a[n];
            a[n] = 0;
            out(x,
                "<w:p><w:pPr><w:jc w:val=\"center\"/></w:pPr><w:r><w:rPr><w:sz w:val=\"%d\"/></w:rPr><w:t xml:space=\"preserve\">",
                CLAMP((int)(size >> 15), 16, 144));
            esc8(x->x, a);
            out(x, "</w:t></w:r></w:p>");
            a += n + (keep != 0);
        }
        out(x, "</w:txbxContent></v:textbox></v:shape></w:pict>");
        free(s8);
        return;
    }
    u32 id = 0;
    if (orec_find(s->c, 0xF00D, &q)) id = g32(q.c, 0);
    else prop_get(&p, 0x80, &id);
    if (id >> 16 && !(id & 0xFFFF) && x->depth < 6) {
        x->depth++;
        bool some = box(x, id >> 16);
        x->depth--;
        if (some) return;
    }
    x->lost |= LOST_SHAPES;
}

static void drawing(struct odoc *x, u32 cp) {
    struct cut c = table_at(x, x->band ? 0x1E2 : 0x1DA);
    int n = c.n < 30 ? 0 : (c.n - 4) / 30;
    u32 at = cp - (x->band ? part_start(x, 2) : 0);
    for (int i = 0; i < n && !x->old; i++) {
        if (g32(c, 4 * i) != at) continue;
        struct cut s = part_of(c, 4 * (n + 1) + 26 * i, 26);
        struct orec r;
        if (shape_find(x, g32(s, 0), &r))
            shape_out(
                x, &r, fabs((double)g32s(s, 12) - g32s(s, 4)) / 20, fabs((double)g32s(s, 16) - g32s(s, 8)) / 20, 0);
        return;
    }
    x->lost |= LOST_SHAPES;
}

// ---- notes
static void note(struct odoc *x, u32 cp, int end) {  // the note whose mark stands at cp
    struct cut ref = table_at(x,
                   x->old    ? end ? 0x1D2 : 0x68
                       : end ? 0x20A
                             : 0xAA),
               txt = table_at(x,
                   x->old    ? end ? 0x1DA : 0x70
                       : end ? 0x212
                             : 0xB2);
    int n = ref.n < 6 ? 0 : (ref.n - 4) / 6;
    for (int i = 0; i < n; i++) {
        if (g32(ref, 4 * i) != cp || 4 * (size_t)i + 8 > txt.n) continue;
        u32 base = part_start(x, end ? 5 : 1), a = base + g32(txt, 4 * i), b = base + g32(txt, 4 * i + 4);
        bool own = !g16(ref, 4 * (n + 1) + 2 * i);  // a sign that somebody typed
        out(x, "<w:%s w:id=\"%d\"%s/>", end ? "endnoteReference" : "footnoteReference", i + 1,
            own ? " w:customMarkFollows=\"1\"" : "");
        struct str *to = x->x;
        x->x = &x->notes[end];
        out(x, "<w:%s w:id=\"%d\">", end ? "endnote" : "footnote", i + 1);
        x->depth++;
        if (b > a && x->depth < 8) story(x, a, b);
        x->depth--;
        out(x, "</w:%s>", end ? "endnote" : "footnote");
        x->x = to;
        x->count[end]++;
        return;
    }
}

static bool note_here(const struct odoc *x, u32 cp, int end) {
    struct cut ref = table_at(x, x->old ? end ? 0x1D2 : 0x68 : end ? 0x20A : 0xAA);
    int n = ref.n < 6 ? 0 : (ref.n - 4) / 6, lo = 0, hi = n;
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (g32(ref, 4 * m) <= cp) lo = m;
        else hi = m;
    }
    return n && g32(ref, 4 * lo) == cp;
}

// ---- fields
static bool shown(const struct odoc *x) {
    for (int i = 0; i < x->nf && i < LEN(x->f); i++)
        if (x->f[i].part == 1 || x->f[i].shown) return false;
    return true;
}

static void check_box(struct odoc *x, u32 at, const struct chp *c, const struct chp *base) {  // [x] of a form
    struct cut p = part_of(x->data, at, SIZE_MAX);
    p = part_of(p, g16(p, 4), g32(p, 0) - MIN(g32(p, 0), g16(p, 4)));
    if (g32(p, 0) != NONE) return;
    u32 bits = g16(p, 4), res = bits >> 2 & 31;
    if ((bits & 3) != 1) return;
    if (res == 25) {
        int l = g16(p, 10);
        res = g16(p, 12 + 2 * l + 2) & 1;
    }
    out(x, "<w:r>");
    rpr_out(x, c, base);
    out(x, "<w:t>%s</w:t></w:r>", res ? "☑" : "☐");
}

static void field_char(struct odoc *x, u32 c, const struct chp *look, const struct chp *base) {
    if (c == 0x13) {
        if (x->nf < LEN(x->f)) {
            struct field *f = &x->f[x->nf];
            f->part = 1, f->link = f->shown = false, f->does.n = 0;
            put(&f->does, "", 0);
        }
        x->nf++;
        return;
    }
    if (!x->nf) return;
    if (c == 0x15) {
        x->nf--;
        if (x->nf >= LEN(x->f)) return;
        struct field *f = &x->f[x->nf];
        if (f->link || f->shown) out(x, "<w:r><w:fldChar w:fldCharType=\"end\"/></w:r>");
        else if (f->part == 1 && shown(x)) {  // it gave nothing: a letter by its number, a number in a header
            const char *s = f->does.b ? f->does.b : "";
            while (*s == ' ') s++;
            if (!strncasecmp(s, "SYMBOL ", 7)) {
                u32 v = strtoul(s + 7, NULL, 0);
                const char *q = strstr(s, "\\f");
                char name[64] = "Symbol";
                if (q && (q = strchr(q, '"')))
                    snprintf(name, sizeof(name), "%.*s", (int)MIN(strcspn(q + 1, "\""), 60), q + 1);
                if (v) out(x, "<w:r><w:sym w:font=\"%s\" w:char=\"F0%02X\"/></w:r>", name, v & 255);
            }
        }
        f->part = 0, f->link = f->shown = false;
        return;
    }
    if (x->nf > LEN(x->f)) return;
    struct field *f = &x->f[x->nf - 1];
    bool top = true;
    for (int i = 0; i < x->nf - 1; i++) top &= x->f[i].part == 2;
    f->part = 2;
    if (!top) return;
    const char *s = f->does.b ? f->does.b : "";
    while (*s == ' ') s++;
    bool link = !strncasecmp(s, "HYPERLINK", 9), page = false;
    static const char *const W[] = { "PAGE", "NUMPAGES", "SECTIONPAGES", "TITLE", "DATE", "PRINTDATE", "SAVEDATE",
        "CREATEDATE", "TIME" };
    int n = strcspn(s, " \\");
    for (int i = 0; i < LEN(W); i++) page |= n == (int)strlen(W[i]) && !strncasecmp(s, W[i], n);
    if (link) {
        const char *l = strstr(s, "\\l"), *q = strchr(s, '"');
        link = q && (!l || q < l) && q[1] != '"';  // not a place in this text
    }
    if (link || (page && x->band)) {
        out(x, "<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\">");
        esc8(x->x, s);
        out(x, "</w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r>");
        f->link = link, f->shown = !link;
    } else x->lost |= LOST_FIELDS;
}

// ---- letters
static void flush(struct odoc *x, struct str *t, const struct chp *c, const struct chp *base) {
    if (!t->n) return;
    out(x, "<w:r>");
    rpr_out(x, c, base);
    out(x, "<w:t xml:space=\"preserve\">");
    xsafe(x->x, t->b, t->n);
    out(x, "</w:t></w:r>");
    t->n = 0;
}

static u32 letter(const struct odoc *x, const struct piece *q, u32 cp, const struct chp *c) {
    u32 fc = q->fc + (cp - q->cp) * (q->one ? 1 : 2);
    if (!q->one) return g16(x->w, fc);
    u32 b = g8(x->w, fc);
    if (b < 0x80) return b;
    int set = x->old && c->font < x->nfont ? x->font[c->font].set : 0;
    return cp_char(set ? cp_of_font(set) : x->cp, b);
}

static void runs(struct odoc *x, u32 a, u32 b, const struct chp *base) {
    struct str t = { 0 };
    struct chp last = *base;
    u32 high = 0;
    for (u32 cp = a, n; cp < b; cp += n) {
        struct chp c = chp_at(x, cp, base, &n);
        n = MIN(n, b - cp);
        const struct piece *q = &x->pc[piece_of(x, cp)];
        struct chp same = c;  // what does not change the look
        same.ins = last.ins, same.spec = last.spec, same.data = last.data, same.ole = last.ole, same.pic = last.pic;
        if (memcmp(&same, &last, sizeof(c))) flush(x, &t, &last, base);
        last = c;
        x->lost |= c.del || c.ins ? LOST_CHANGES : 0;
        for (u32 i = 0; i < n; i++) {
            u32 ch = letter(x, q, cp + i, &c);
            if (ch >= 0x13 && ch <= 0x15) {
                flush(x, &t, &c, base);
                field_char(x, ch, &c, base);
                continue;
            }
            bool see = shown(x);
            if (!see) {
                struct field *f = x->nf && x->nf <= LEN(x->f) ? &x->f[x->nf - 1] : NULL;
                char u[8];
                if (f && f->part == 1 && ch >= 32 && f->does.n < 4000) put(&f->does, u, utf8_put(u, ch));
                if (ch == 1 && c.data && x->nf == 1 && f && f->part == 1 && !c.del) check_box(x, c.pic, &c, base);
                continue;
            }
            if (c.del || c.hide) continue;
            if (c.sym) {
                flush(x, &t, &c, base);
                out(x, "<w:r>");
                rpr_out(x, &c, base);
                out(x, "<w:sym w:font=\"");
                esc8(x->x, font_name(x, c.symf));
                out(x, "\" w:char=\"%04X\"/></w:r>", c.symc < 0x100 ? c.symc | 0xF000 : c.symc);
                continue;
            }
            if (ch < 32 || c.spec) {
                int end;
                if (ch == 2 || (c.spec && ch != 1 && ch != 8 && ch != 5) || (ch < 9 && ch != 1 && ch != 8 && ch != 5)) {
                    if (ch != 2) continue;
                    flush(x, &t, &c, base);
                    out(x, "<w:r>");
                    rpr_out(x, &c, base);
                    if (cp + i < part_start(x, 1) &&
                        ((end = 0, note_here(x, cp + i, 0)) || (end = 1, note_here(x, cp + i, 1))))
                        note(x, cp + i, end);
                    else out(x, "<w:footnoteRef/>");
                    out(x, "</w:r>");
                    continue;
                }
                const char *w = ch == 9 ? "<w:tab/>"
                    : ch == 0x0B        ? "<w:br/>"
                    : ch == 0x0C        ? "<w:br w:type=\"page\"/>"
                    : ch == 0x1E        ? "<w:noBreakHyphen/>"
                                        : NULL;
                if (w || ch == 1 || ch == 8) {
                    flush(x, &t, &c, base);
                    out(x, "<w:r>");
                    rpr_out(x, &c, base);
                    if (w) out(x, "%s", w);
                    else if (ch == 8) drawing(x, cp + i);
                    else if (!c.data && !c.ole && c.spec) picture(x, c.pic);
                    out(x, "</w:r>");
                } else if (ch == 5) x->lost |= LOST_COMMENTS;
                continue;
            }
            if (x->signed_ && cp + i < part_start(x, 1) &&
                (note_here(x, cp + i, 0) || note_here(x, cp + i, 1))) {  // a note with a sign of its own
                char u[8];
                put(&t, u, utf8_put(u, ch));
                flush(x, &t, &c, base);
                out(x, "<w:r>");
                note(x, cp + i, !note_here(x, cp + i, 0));
                out(x, "</w:r>");
                continue;
            }
            if (ch >= 0xD800 && ch < 0xDC00) {
                high = ch;
                continue;
            }
            if (ch >= 0xDC00 && ch < 0xE000) ch = high ? 0x10000 + ((high - 0xD800) << 10) + (ch - 0xDC00) : 0xFFFD;
            high = 0;
            char u[8];
            put(&t, u, utf8_put(u, ch));
        }
        // looks of the same kind go on in the same run
    }
    flush(x, &t, &last, base);
    free(t.b);
}

// ---- paragraphs -----------------------------------------------------------------------------------
static struct pap pap_at(struct odoc *x, u32 cp) {  // of the paragraph whose mark is at cp
    int k;
    u32 fc = fc_of(x, cp, &k);
    struct cut l = papx_at(x, fc);
    struct sty *s = para_style(x, g16(l, 0));
    struct pap p = s->p;
    p.style = s >= x->st && s < x->st + x->nst ? s - x->st : 0;
    pap_do(x, &p, part_of(l, 2, SIZE_MAX), 0);
    u8 own[4];
    struct cut m = quick(x, k, own);
    if (m.n) pap_do(x, &p, m, 0);
    return p;
}

static bool sect_end(const struct odoc *x, u32 cp) {  // the mark at cp ends a section
    struct cut c = table_at(x, x->old ? 0x88 : 0xCA);
    int n = c.n < 16 ? 0 : (c.n - 4) / 16, lo = 0, hi = n;
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (g32(c, 4 * m) <= cp + 1) lo = m;
        else hi = m;
    }
    return n && (g32(c, 4 * lo) == cp + 1 || g32(c, 4 * lo + 4) == cp + 1);
}

static struct plist paras(struct odoc *x, u32 from, u32 to, bool sections) {
    struct plist l = { 0 };
    int room = 0;
    to = MIN(to, x->pc[x->npc].cp);
    for (u32 cp = from, a = from; cp < to; cp++) {
        u32 c = raw_at(x, cp);
        bool end = c == 13 || c == 7 || (c == 12 && sections && sect_end(x, cp));
        if (!end && cp + 1 < to) continue;
        if (l.n == room) {
            room = room ? room * 2 : 64;
            l.p = realloc(l.p, room * sizeof(*l.p));
        }
        struct pap p = pap_at(x, cp);
        bool in = p.itap > 0;
        l.p[l.n++] =
            (struct pline){ a, end ? cp : cp + 1, p.itap, in && (p.itap > 1 ? p.icell && !p.ittp : c == 7 && !p.ttp),
                in && (p.itap > 1 ? p.ittp : p.ttp && c == 7), c == 12 && end };
        a = cp + 1;
    }
    return l;
}

static void para_out(struct odoc *x, const struct pline *l) {
    struct pap p = pap_at(x, MIN(l->b, x->pc[x->npc].cp - 1));
    struct sty *s = para_style(x, p.style);
    s->used = true;
    out(x, "<w:p><w:pPr><w:pStyle w:val=\"s%d\"/>", p.style);
    ppr_out(x, &p, &s->p, true);
    u32 n;
    struct chp mark = chp_at(x, MIN(l->b, x->pc[x->npc].cp - 1), &s->c, &n);
    mark.hide = s->c.hide;
    rpr_out(x, &mark, &s->c);
    if (l->sect) sect_out(x, l->b);
    out(x, "</w:pPr>");
    runs(x, l->a, l->b, &s->c);
    out(x, "</w:p>");
}

// ---- tables ---------------------------------------------------------------------------------------
static void tap_do(const struct odoc *x, struct tap *t, struct cut c, int depth) {
    int op;
    struct cut a;
    while (sprm_next(x, &c, &op, &a)) {
        int v = g16s(a, 0), f = g8(a, 0), l = MIN(g8(a, 1), t->n);
        switch (op) {
        case 0x5400:
        case 0x548A: t->jc = v; break;
        case 0x9601:
            for (int i = 0, by = v - (t->edge[0] + t->gap); i <= t->n && t->n; i++) t->edge[i] += by;
            break;
        case 0x9602:
            if (t->n) t->edge[0] += t->gap - v;
            t->gap = v;
            break;
        case 0x3404: t->head = f; break;
        case 0x9407: t->high = v; break;
        case 0xD605:
            for (int i = 0; i < 6; i++) t->b[i] = brc80(x, a, i * (x->old ? 2 : 4));
            break;
        case 0xD613:
            for (int i = 0; i < 6; i++) t->b[i] = brc(a, i * 8);
            break;
        case 0xD608: {
            int n = MIN(f, MOST_CELLS - 1), size = x->old ? 10 : 20;
            memset(t->c, 0, sizeof(t->c));
            t->n = n;
            for (int i = 0; i <= n; i++) t->edge[i] = g16s(a, 1 + 2 * i);
            for (int i = 0; i < n; i++) {
                struct cut q = part_of(a, 1 + 2 * (n + 1) + i * size, size);
                u32 k = g16(q, 0);
                struct tc *o = &t->c[i];
                o->shade = NONE;
                o->joined = k >> 1 & 1;
                if (!x->old) o->vjoin = k >> 5 & 1 && !(k >> 6 & 1), o->vtop = k >> 6 & 1, o->va = k >> 7 & 3;
                for (int e = 0; e < 4 && q.n; e++) o->b[e] = brc80(x, q, x->old ? 2 + 2 * e : 4 + 4 * e);
            }
            break;
        }
        case 0xD609:
            for (int i = 0; i < t->n && 2 * (size_t)i + 2 <= a.n; i++) t->c[i].shade = shd80(g16(a, 2 * i));
            break;
        case 0xD612:
        case 0xD616:
        case 0xD60C: {
            int from = op == 0xD612 ? 0 : op == 0xD616 ? 22 : 44;
            for (int i = 0; from + i < t->n && 10 * (size_t)i + 10 <= a.n; i++) t->c[from + i].shade = shd(a, 10 * i);
            break;
        }
        case 0x7627:
            for (int i = f; i < l; i++) t->c[i].shade = shd80(g16(a, 2));
            break;
        case 0xD62D:
            for (int i = f; i < l; i++) t->c[i].shade = shd(a, 2);
            break;
        case 0xD620:
        case 0xD62F:
            for (int i = f; i < l; i++)
                for (int e = 0; e < 4; e++)
                    if (g8(a, 2) >> e & 1) t->c[i].b[e] = op == 0xD620 ? brc80(x, a, 3) : brc(a, 3);
            break;
        case 0xD62B:
            if (f < t->n) t->c[f].vjoin = g8(a, 1) == 1, t->c[f].vtop = g8(a, 1) == 3;
            break;
        case 0xD62C:
            for (int i = f; i < l; i++) t->c[i].va = g8(a, 2);
            break;
        case 0xD634:
            if (g8(a, 3) == 3) {
                int w = g16(a, 4), s = g8(a, 2);
                if (s & 1) t->top = w;
                if (s & 4) t->bottom = w;
                if (s & 2) t->gap = w;
            }
            break;
        case 0x7623:
            for (int i = f, by = 0, was = t->edge[MIN(f, t->n)], w; i < t->n; i++) {
                w = t->edge[i + 1] - was, was = t->edge[i + 1];
                if (i < l) by += g16s(a, 2) - w;
                t->edge[i + 1] += by;
            }
            break;
        case 0x5622:
            if (f < l) {
                int n = l - f, by = t->edge[l] - t->edge[f];
                for (int i = f; i + n < t->n; i++) t->c[i] = t->c[i + n];
                for (int i = f; i + n <= t->n; i++) t->edge[i] = t->edge[i + n] - by;
                t->n -= n;
            }
            break;
        case 0x7621: {
            int n = MIN(g8(a, 1), MOST_CELLS - 1 - t->n), w = g16(a, 2);
            for (; t->n < f && n > 0; n--)
                t->edge[t->n + 1] = t->edge[t->n] + w, t->c[t->n++] = (struct tc){ .shade = NONE };
            if (n <= 0) break;
            for (int i = t->n - 1; i >= f; i--) t->c[i + n] = t->c[i];
            for (int i = t->n; i >= f; i--) t->edge[i + n] = t->edge[i] + n * w;
            for (int i = 0; i < n; i++) t->edge[f + i] = t->edge[f] + i * w, t->c[f + i] = (struct tc){ .shade = NONE };
            t->n += n;
            break;
        }
        case 0x5624:
            for (int i = f + 1; i < l; i++) t->c[i].joined = true;
            break;
        case 0x6645:
        case 0x6646:
        case 0x646B:
            if (depth < 3) tap_do(x, t, far_list(x, a), depth + 1);
            break;
        }
    }
}

static void tap_at(struct odoc *x, u32 cp, struct tap *t) {
    memset(t, 0, sizeof(*t));
    t->gap = 108;
    int k;
    u32 fc = fc_of(x, MIN(cp, x->pc[x->npc].cp - 1), &k);
    struct cut l = papx_at(x, fc);
    tap_do(x, t, part_of(l, 2, SIZE_MAX), 0);
    u8 own[4];
    struct cut m = quick(x, k, own);
    if (m.n) tap_do(x, t, m, 0);
}

static int by_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static int edge_no(const int *e, int n, int v) {
    int k = 0;
    for (int i = 1; i < n; i++)
        if (abs(e[i] - v) < abs(e[k] - v)) k = i;
    return k;
}

static void table_out(struct odoc *x, const struct plist *l, int from, int to, int depth) {  // depth: of its paragraphs
    // the rows and all places where cells begin and end
    int *rows = malloc((to - from + 1) * sizeof(int)), nr = 0, *e = NULL, ne = 0, room = 0;
    struct tap *t = malloc(sizeof(*t));
    bool lines = false, shape = false;
    struct line b[6] = { 0 }, one = { 0 };
    int gap = 108, jc = 0, top = 0, bottom = 0, sides = 0, drawn = 0;
    for (int i = from; i < to; i++) {
        if (!l->p[i].row || l->p[i].itap != depth) continue;
        rows[nr++] = i;
        tap_at(x, l->p[i].b, t);
        if (!shape && t->n) shape = true, gap = t->gap, jc = t->jc, top = t->top, bottom = t->bottom;
        if (ne + t->n + 1 > room) e = realloc(e, (room = 2 * room + 200) * sizeof(int));
        for (int k = 0; k <= t->n && t->n; k++) e[ne++] = t->edge[k];
        for (int k = 0; k < 6; k++)
            if (!lines && t->b[k].kind) memcpy(b, t->b, sizeof(b)), lines = true;
        for (int c = 0; c < t->n; c++)
            for (int k = 0; k < 4; k++) {
                const struct line *q = &t->c[c].b[k];
                sides++;
                if (!q->kind) continue;
                if (!drawn++) one = *q;
            }
        // the same place many times: not kept
        if (ne > 5000) {
            qsort(e, ne, sizeof(int), by_int);
            int m = 0;
            for (int k = 0; k < ne; k++)
                if (!k || e[k] != e[m - 1]) e[m++] = e[k];
            ne = m;
        }
    }
    if (!lines && drawn * 3 > sides) {  // the cells say it, not the table; a line here and there does not make a grid
        lines = true;
        for (int q = 0; q < 6; q++) b[q] = one;
    }
    if (ne) qsort(e, ne, sizeof(int), by_int);
    int near_ = 30, n = 0, *g = malloc((ne + 2) * sizeof(int));
    for (;; near_ = near_ * 3 / 2) {
        n = 0;
        for (int i = 0; i < ne; i++)
            if (!n || e[i] - g[n - 1] >= near_) g[n++] = e[i];
        if (n <= 33) break;
    }
    if (n < 2) {  // the file does not say it: as many as the row with the most cells has
        int most = 1;
        for (int r = 0, i = from; r < nr; r++) {
            int k = 0;
            for (; i <= rows[r]; i++) k += l->p[i].cell && l->p[i].itap == depth;
            most = MAX(most, k);
        }
        most = MIN(most, 32);
        g = realloc(g, (most + 2) * sizeof(int));
        for (n = 0; n <= most; n++) g[n] = -108 + 9000 * n / most;
    }
    out(x, "<w:tbl><w:tblPr>");
    if (jc == 1 || jc == 2) out(x, "<w:jc w:val=\"%s\"/>", JC[jc]);
    out(x, "<w:tblInd w:w=\"%d\" w:type=\"dxa\"/>", g[0] + gap);
    if (lines) {
        static const char *const S[] = { "top", "left", "bottom", "right", "insideH", "insideV" };
        out(x, "<w:tblBorders>");
        for (int i = 0; i < 6; i++) line_out(x, S[i], &b[i]);
        out(x, "</w:tblBorders>");
    }
    out(x,
        "<w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:top w:w=\"%d\" w:type=\"dxa\"/><w:left w:w=\"%d\" w:type=\"dxa\"/><w:bottom w:w=\"%d\" w:type=\"dxa\"/><w:right w:w=\"%d\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>",
        top, gap, bottom, gap);
    for (int i = 0; i + 1 < n; i++) out(x, "<w:gridCol w:w=\"%d\"/>", g[i + 1] - g[i]);
    out(x, "</w:tblGrid>");
    int i = from;
    for (int r = 0; r < nr; r++) {
        int last = rows[r];
        tap_at(x, l->p[last].b, t);
        if (!t->n) {
            for (int k = i; k < last; k++) t->n += l->p[k].cell && l->p[k].itap == depth;
            t->n = CLAMP(t->n, 1, n - 1);
            for (int k = 0; k <= t->n; k++) t->edge[k] = g[k];
            for (int k = 0; k < t->n; k++) t->c[k] = (struct tc){ .shade = NONE };
        }
        int at = edge_no(g, n, t->edge[0]);
        out(x, "<w:tr><w:trPr>");
        if (at) out(x, "<w:gridBefore w:val=\"%d\"/>", at);
        if (t->high)
            out(x, "<w:trHeight w:val=\"%d\" w:hRule=\"%s\"/>", abs(t->high), t->high < 0 ? "exact" : "atLeast");
        if (t->head) out(x, "<w:tblHeader/>");
        out(x, "</w:trPr>");
        for (int c = 0; c < t->n;) {
            int z = c + 1;
            while (z < t->n && (t->c[z].joined || edge_no(g, n, t->edge[z + 1]) == edge_no(g, n, t->edge[z]))) z++;
            int right = MAX(edge_no(g, n, t->edge[z]), at + 1);
            const struct tc *q = &t->c[c];
            out(x, "<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/>", MAX(t->edge[z] - t->edge[c], 0));
            if (right - at > 1) out(x, "<w:gridSpan w:val=\"%d\"/>", right - at);
            if (q->vtop || q->vjoin) out(x, "<w:vMerge%s/>", q->vjoin ? "" : " w:val=\"restart\"");
            if (q->shade != NONE) out(x, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", hex6(q->shade));
            if (q->va == 1 || q->va == 2) out(x, "<w:vAlign w:val=\"%s\"/>", q->va == 1 ? "center" : "bottom");
            out(x, "</w:tcPr>");
            size_t was = x->x->n;
            for (int k = c; k < z; k++) {  // of cells that were joined, only the first one shows its text
                int s = i;
                while (i < last && !(l->p[i].cell && l->p[i].itap == depth)) i++;
                if (i < last) i++;
                if (k == c) blocks(x, l, s, i, depth);
            }
            if (x->x->n == was) out(x, "<w:p/>");
            out(x, "</w:tc>");
            at = right, c = z;
        }
        if (i < last) {  // more cells in the text than in the row: they belong to the last one
            for (int k = i; k < last; k++)
                if (l->p[k].b > l->p[k].a) {
                    out(x, "<w:tc><w:tcPr/>");
                    blocks(x, l, i, last, depth);
                    out(x, "</w:tc>");
                    break;
                }
        }
        i = last + 1;
        out(x, "</w:tr>");
    }
    out(x, "</w:tbl>");
    free(rows), free(e), free(g), free(t);
}

static void blocks(struct odoc *x, const struct plist *l, int from, int to, int depth) {
    for (int i = from; i < to;) {
        if (l->p[i].itap <= depth || depth > 6) {
            if (!l->p[i].row) para_out(x, &l->p[i]);
            i++;
            continue;
        }
        int e = i;
        while (e < to && l->p[e].itap > depth) e++;
        int last = e;
        while (last > i && !(l->p[last - 1].row && l->p[last - 1].itap == depth + 1)) last--;
        if (last > i) table_out(x, l, i, last, depth + 1);
        for (int k = last; k < e; k++) para_out(x, &l->p[k]);  // rows without an end
        i = e;
    }
}

// ---- sections, headers, lists, the parts ----------------------------------------------------------
static int sect_no(const struct odoc *x, u32 cp) {
    struct cut c = table_at(x, x->old ? 0x88 : 0xCA);
    int n = c.n < 16 ? 0 : (c.n - 4) / 16;
    for (int i = 0; i < n; i++)
        if (cp < g32(c, 4 * i + 4)) return i;
    return MAX(n - 1, 0);
}

static struct cut sect_look(const struct odoc *x, int i) {
    struct cut c = table_at(x, x->old ? 0x88 : 0xCA);
    int n = c.n < 16 ? 0 : (c.n - 4) / 16;
    u32 at = i < n ? g32(c, 4 * (n + 1) + 12 * i + 2) : NONE;
    return at == NONE ? (struct cut){ NULL, 0 } : part_of(x->w, (size_t)at + 2, g16(x->w, at));
}

// Which entry of the table of headers it is, -1: it has none. Word 6 kept only those that are there and a sign for each
// of them.
static int band_no(const struct odoc *x, int sect, int which) {
    if (!x->old) return 6 + 6 * sect + which;
    int no = __builtin_popcount(g8(table_at(x, 0x150), 1) & 63);
    for (int i = 0; i <= sect; i++) {
        struct cut s = sect_look(x, i), a;
        int op, has = 0;
        while (sprm_next(x, &s, &op, &a)) has = op == 0x3014 ? g8(a, 0) & 63 : has;
        if (i == sect) return has >> which & 1 ? no + __builtin_popcount(has & ((1 << which) - 1)) : -1;
        no += __builtin_popcount(has);
    }
    return -1;
}

static void band_out(struct odoc *x, int sect,
    int which) {  // 1 header, 3 footer, 4 and 5 of the first page; of the section or the ones before
    struct cut c = table_at(x, x->old ? 0xB0 : 0xF2);
    u32 base = part_start(x, 2);
    for (; sect >= 0; sect--) {
        int no = band_no(x, sect, which);
        size_t at = 4 * (size_t)no;
        if (no < 0 || at + 8 > c.n) continue;
        u32 a = g32(c, at), b = g32(c, at + 4);
        if (b <= a + 1) continue;
        struct str o = { 0 }, *was = x->x;
        x->x = &o;
        x->band = true;
        bool head = which == 1 || which == 4;
        const char *tag = head ? "hdr" : "ftr";
        out(x, "<w:%s>", tag);
        story(x, base + a, base + b - 1);
        out(x, "</w:%s>", tag);
        x->band = false;
        x->x = was;
        char nm[40];
        snprintf(nm, sizeof(nm), "%s%d.xml", head ? "header" : "footer", ++x->nhead);
        int id = rel_add(x, nm, head ? "header" : "footer");
        zip_part(x->z, sfmt("word/%s", nm), o.b, o.n);
        out(x, "<w:%sReference w:type=\"%s\" r:id=\"rId%d\"/>", head ? "header" : "footer",
            which > 3 ? "first" : "default", id);
        return;
    }
}

static void sect_out(struct odoc *x, u32 cp) {
    int i = sect_no(x, cp), op;
    int w = 12240, h = 15840, l = 1800, r = 1800, t = 1440, b = 1440, bkc = 2, cols = 1, up = 720, low = 720;
    bool first = false;
    struct cut s = sect_look(x, i), a;
    while (sprm_next(x, &s, &op, &a)) {
        int v = g16s(a, 0);
        switch (op) {
        case 0x3009: bkc = g8(a, 0); break;
        case 0x300A: first = g8(a, 0); break;
        case 0x500B: cols = g16(a, 0) + 1; break;
        case 0xB01F: w = g16(a, 0); break;
        case 0xB020: h = g16(a, 0); break;
        case 0xB021: l = v; break;
        case 0xB022: r = v; break;
        case 0x9023: t = v; break;
        case 0x9024: b = v; break;
        case 0xB017: up = g16(a, 0); break;
        case 0xB018: low = g16(a, 0); break;
        }
    }
    out(x, "<w:sectPr>");
    for (int k = 1; k < (first ? 6 : 4) && !x->depth; k++)
        if (k != 2) band_out(x, i, k);
    static const char *const K[] = { "continuous", "nextColumn", "nextPage", "evenPage", "oddPage" };
    out(x,
        "<w:type w:val=\"%s\"/><w:pgSz w:w=\"%d\" w:h=\"%d\"/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" w:left=\"%d\" w:header=\"%d\" w:footer=\"%d\"/><w:cols w:num=\"%d\"/>%s</w:sectPr>",
        K[MIN(bkc, 4)], w, h, t, r, b, l, up, low, CLAMP(cols, 1, 45), first ? "<w:titlePg/>" : "");
}

static size_t level_out(struct odoc *x, struct cut c, int lv) {  // returns how long it is in the file
    int nfc = g8(c, 4), np = g8(c, 25), nc = g8(c, 24);
    struct cut papx = part_of(c, 28, np), t = part_of(c, 28 + np + nc, SIZE_MAX);
    int n = g16(t, 0);
    static const char *const F[] = { "decimal", "upperRoman", "lowerRoman", "upperLetter", "lowerLetter", "ordinal",
        "cardinalText", "ordinalText" };
    out(x, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/><w:lvlText w:val=\"", lv, g32s(c, 0),
        nfc < LEN(F)     ? F[nfc]
            : nfc == 22  ? "decimalZero"
            : nfc == 23  ? "bullet"
            : nfc == 255 ? "none"
                         : "decimal");
    u32 hi = 0;
    for (int i = 0; i < n && i < 100; i++) {
        u32 u = g16(t, 2 + 2 * i);
        char u8_[8];
        if (nfc != 23 && u < 9) out(x, "%%%d", u + 1);
        else if (u >= 0xD800 && u < 0xDC00) hi = u;
        else if (u >= 32) {
            if (u >= 0xDC00 && u < 0xE000) u = 0x10000 + ((hi ? hi - 0xD800 : 0) << 10) + (u - 0xDC00);
            u8_[utf8_put(u8_, u)] = 0;
            esc8(x->x, u8_);
        }
    }
    struct pap p = { .line = 240, .multi = true, .outline = 9, .shade = NONE };
    pap_do(x, &p, papx, 0);
    out(x, "\"/><w:pPr><w:ind w:left=\"%d\" w:%s=\"%d\"/></w:pPr></w:lvl>", p.left,
        p.first < 0 ? "hanging" : "firstLine", abs(p.first));
    return 28 + np + nc + 2 + 2 * (size_t)n;
}

static void lists_out(struct odoc *x) {
    u32 at = g32(x->w, 0x2E2), len = g32(x->w, 0x2E6);
    struct cut l = part_of(x->t, at, len), more = part_of(x->t, (size_t)at + len, SIZE_MAX), f = table_at(x, 0x2EA);
    int n = len ? MIN(g16(l, 0), 4000) : 0, nf = f.n ? MIN(g32(f, 0), 2046) : 0;
    struct str o = { 0 }, *was = x->x;
    x->x = &o;
    out(x, "<w:numbering>");
    for (int i = 0; i < n; i++) {
        struct cut q = part_of(l, 2 + 28 * (size_t)i, 28);
        bool one = g8(q, 26) & 1;
        out(x, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"%s\"/>", i,
            one ? "singleLevel"
                : g8(q, 26) & 0x10 ? "hybridMultilevel"
                                   : "multilevel");
        for (int k = 0; k < (one ? 1 : 9) && more.n; k++) more = part_of(more, level_out(x, more, k), SIZE_MAX);
        out(x, "</w:abstractNum>");
    }
    struct cut d = part_of(f, 4 + 16 * (size_t)nf, SIZE_MAX);
    for (int i = 0; i < nf; i++) {
        struct cut q = part_of(f, 4 + 16 * (size_t)i, 16);
        int k = 0, nl = MIN(g8(q, 12), 9);
        while (k < n && g32(l, 2 + 28 * (size_t)k) != g32(q, 0)) k++;
        out(x, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/>", i + 1, k);
        d = part_of(d, 4, SIZE_MAX);
        for (int j = 0; j < nl && d.n; j++) {
            u32 v = g32(d, 4);
            out(x, "<w:lvlOverride w:ilvl=\"%d\">", v & 15);
            size_t go = 8;
            if (v & 16 && !(v & 32)) out(x, "<w:startOverride w:val=\"%d\"/>", g32s(d, 0));
            if (v & 32) go += level_out(x, part_of(d, 8, SIZE_MAX), v & 15);
            out(x, "</w:lvlOverride>");
            d = part_of(d, go, SIZE_MAX);
        }
        out(x, "</w:num>");
    }
    out(x, "</w:numbering>");
    x->x = was;
    zip_part(x->z, "word/numbering.xml", o.b, o.n);
}

static void styles_out(struct odoc *x) {
    struct str o = { 0 }, *was = x->x;
    x->x = &o;
    out(x, "<w:styles><w:docDefaults><w:rPrDefault>");
    struct chp c = PLAIN;
    rpr_out(x, &c, NULL);
    out(x, "</w:rPrDefault><w:pPrDefault/></w:docDefaults>");
    for (int i = 0; i < MAX(x->nst, 1); i++) {
        if (i && (!style_at(x, i, 1) || !x->st[i].used)) continue;
        struct sty *s = para_style(x, i);
        const char *n = s->sti == 0      ? "Normal"
            : s->sti == 34               ? "caption"
            : s->sti == 62               ? "Title"
            : s->sti == 74               ? "Subtitle"
            : s->sti >= 1 && s->sti <= 9 ? sfmt("heading %d", s->sti)
            : s->name && *s->name        ? s->name
                                         : "Style";
        out(x, "<w:style w:type=\"paragraph\"%s w:styleId=\"s%d\"><w:name w:val=\"", i ? "" : " w:default=\"1\"", i);
        esc8(x->x, n);
        out(x, "\"/><w:pPr>");
        ppr_out(x, &s->p, NULL, true);
        out(x, "</w:pPr>");
        rpr_out(x, &s->c, &PLAIN);
        out(x, "</w:style>");
    }
    out(x, "</w:styles>");
    x->x = was;
    zip_part(x->z, "word/styles.xml", o.b, o.n);
}

static void rels_out(struct odoc *x, const char *name) {
    struct str o = { 0 };
    put(&o, "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    for (int i = 0; i < x->npic; i++) {
        char ext[8] = "bin";
        if (x->pic[i].at) store_ext(x, x->pic[i].at, ext);
        else art_ext(x->pic[i].b, ext);
        putf(&o,
            "<Relationship Id=\"rIdp%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"media/image%d.%s\"/>",
            i + 1, i + 1, ext);
    }
    if (x->rels.n) put(&o, x->rels.b, x->rels.n);
    put(&o, "</Relationships>", -1);
    zip_part(x->z, name, o.b, o.n);
}

static bool pieces_in(struct odoc *x, struct cut clx) {
    size_t at = 0;
    while (g8(clx, at) == 1) {
        x->prc = realloc(x->prc, (x->nprc + 1) * sizeof(*x->prc));
        x->prc[x->nprc++] = part_of(clx, at + 3, g16(clx, at + 1));
        at += 3 + g16(clx, at + 1);
    }
    struct cut c = part_of(clx, at + 5, g32(clx, at + 1));
    int n = g8(clx, at) != 2 || c.n < 16 ? 0 : (c.n - 4) / 12;
    if (!n) return false;
    x->pc = calloc(n + 2, sizeof(*x->pc));
    for (int i = 0; i < n; i++) {
        u32 cp = g32(c, 4 * i), fc = g32(c, 4 * (n + 1) + 8 * i + 2), next = g32(c, 4 * i + 4);
        if (next <= cp || (x->npc && cp != x->pc[x->npc].cp)) continue;
        struct piece *p = &x->pc[x->npc];
        p->cp = cp, p->one = x->old || fc >> 30 & 1,
        p->fc = x->old ? fc
            : p->one   ? (fc & 0x3FFFFFFF) / 2
                       : fc & 0x3FFFFFFF,
        p->prm = g16(c, 4 * (n + 1) + 8 * i + 6);
        // not more letters than the file has
        u64 end = p->fc + (u64)(next - cp) * (p->one ? 1 : 2);
        if (end > x->w.n) next = p->fc >= x->w.n ? cp : cp + (x->w.n - p->fc) / (p->one ? 1 : 2);
        if (next <= cp) continue;
        x->pc[++x->npc].cp = next;
    }
    return x->npc > 0 && !x->pc[0].cp;
}

static void drawings_in(struct odoc *x, struct cut c) {
    struct orec r, q;
    if (!orec_next(&c, &r) || r.type != 0xF000) return;
    if (orec_find(r.c, 0xF001, &q)) x->arts.store = q.c;
    x->arts.more = x->w;
    while (c.n > 9 && x->ndraw < 100) {
        c = part_of(c, 1, SIZE_MAX);
        if (!orec_next(&c, &r) || r.type != 0xF002) break;
        x->draw = realloc(x->draw, (x->ndraw + 1) * sizeof(*x->draw));
        x->draw[x->ndraw++] = r.c;
    }
}

// the parts of a .docx file; lost: what does not come along; NULL with a reason
static struct odoc *doc_open(const u8 *b, size_t n, char *err, int en) {
    struct odoc *x = calloc(1, sizeof(*x));
    x->o = ole_open(b, n);
    if (x->o) x->w = ole_get(x->o, "WordDocument");
    int fib = g16(x->w, 2), fl = g16(x->w, 10);
    if (x->w.n < 0x200 || (g16(x->w, 0) != 0xA5EC && g16(x->w, 0) != 0xA5DC)) {
        snprintf(err, en,
            x->o && ole_get(x->o, "EncryptedPackage").n
                ? "This file is protected with a password. Save it without one in the program that made it."
                : "There is no text of Word in this file.");
        return x;
    }
    if (fl & 0x100) {
        snprintf(err, en, "This file is protected with a password. Save it without one in the program that made it.");
        return x;
    }
    x->old = fib < 0xC1;
    x->t = x->old ? x->w : ole_get(x->o, fl & 0x200 ? "1Table" : "0Table");
    if (!x->t.n) x->t = ole_get(x->o, fl & 0x200 ? "0Table" : "1Table");
    x->data = x->old ? x->w : ole_get(x->o, "Data");
    x->cp = 1252;
    x->z = zip_made();
    if (!pieces_in(x, table_at(x, x->old ? 0x160 : 0x1A2))) {
        u32 a = g32(x->w, 0x18), z = MIN(g32(x->w, 0x1C), x->w.n);
        if (a >= z) {
            snprintf(err, en, "The file is damaged.");
            return x;
        }
        free(x->pc);
        x->pc = calloc(3, sizeof(*x->pc));
        x->pc[0] = (struct piece){ 0, a, true, 0 }, x->pc[1].cp = z - a, x->npc = 1;
    }
    x->chpx = table_at(x, x->old ? 0xB8 : 0xFA), x->papx = table_at(x, x->old ? 0xC0 : 0x102);
    x->lastc.a = 1;
    fonts_in(x, table_at(x, x->old ? 0xD0 : 0x112));
    if (x->old && x->nfont) x->cp = cp_of_font(x->font[0].set);
    styles_in(x, table_at(x, x->old ? 0x60 : 0xA2));
    if (!x->old) drawings_in(x, table_at(x, 0x22A));
    for (int e = 0; e < 2; e++) {
        struct cut ref = table_at(x, x->old ? e ? 0x1D2 : 0x68 : e ? 0x20A : 0xAA);
        int k = ref.n < 6 ? 0 : (ref.n - 4) / 6;
        for (int i = 0; i < k; i++) x->signed_ |= !g16(ref, 4 * (k + 1) + 2 * i);
    }
    struct str body = { 0 };
    x->x = &body;
    out(x, "<w:document><w:body>");
    u32 end = MIN(g32(x->w, x->old ? 0x34 : 0x4C), x->pc[x->npc].cp);
    if (!end) end = x->pc[x->npc].cp;
    struct plist l = paras(x, 0, end, true);
    blocks(x, &l, 0, l.n, 0);
    free(l.p);
    sect_out(x, end - 1);
    out(x, "</w:body></w:document>");
    styles_out(x);
    if (!x->old) lists_out(x);
    zip_part(x->z, "word/document.xml", body.b, body.n);
    rels_out(x, "word/_rels/document.xml.rels");
    for (int i = 0; i < 2; i++) {
        if (!x->count[i]) continue;
        struct str o = { 0 };
        const char *k = i ? "endnotes" : "footnotes";
        putf(&o, "<w:%s>", k);
        put(&o, x->notes[i].b, x->notes[i].n);
        putf(&o, "</w:%s>", k);
        zip_part(x->z, sfmt("word/%s.xml", k), o.b, o.n);
        rels_out(x, sfmt("word/_rels/%s.xml.rels", k));
    }
    struct cut dop = table_at(x, x->old ? 0x150 : 0x192);
    int tab = g16(dop, 10);
    // Word 97 always added the distances of paragraphs, later ones when a bit says so
    char *set = strdup(sfmt("<w:settings><w:defaultTabStop w:val=\"%d\"/><w:compat>%s</w:compat></w:settings>",
        tab > 20 && tab < 8000 ? tab : 720,
        dop.n < 544 || g8(dop, 516) & 4 ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : ""));
    zip_part(x->z, "word/settings.xml", set, strlen(set));
    return x;
}

static void doc_shut(struct odoc *x) {
    zip_close(x->z);
    for (int i = 0; i < x->nst; i++) free(x->st[i].name);
    for (int i = 0; i < x->nfont; i++) free(x->font[i].name);
    for (int i = 0; i < LEN(x->f); i++) free(x->f[i].does.b);
    free(x->st), free(x->font), free(x->pc), free(x->prc), free(x->draw), free(x->pic);
    free(x->rels.b), free(x->notes[0].b), free(x->notes[1].b);
    ole_close(x->o);
    free(x);
}

struct zipf *doc97_parts(const u8 *b, size_t n, void **keep, char *err, int en) {
    struct odoc *x = doc_open(b, n, err, en);
    *keep = x;
    return x->z;
}

void doc97_shut(void *keep) { doc_shut(keep); }

int doc97_load(struct rdoc *d, const u8 *b, size_t n, char *err, int en) {
    *err = 0;
    struct odoc *x = doc_open(b, n, err, en);
    int r = *err ? -1 : docx_load(d, x->z, err, en);
    if (!r) {
        d->lost |= x->lost;
        ole_info(x->o, d->title, sizeof(d->title), d->author, sizeof(d->author));
    }
    doc_shut(x);
    return r;
}
