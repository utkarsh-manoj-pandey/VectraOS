// SPDX-License-Identifier: GPL-3.0-or-later
// PowerPoint 97 to 2003 (.ppt). Such a file says the same things as a .pptx file, with numbers instead of XML. So its
// records become the parts of a .pptx file in memory, and pptx.c reads them, as olddoc.c does it for Word: masters,
// places, lists, tables and pictures then behave the same way for both. Everything in the file may be damaged or made
// up.
#include "ole.h"
#include "deck.h"

enum { NONE = 0xFFFFFFFF };  // of colours: not said
#define UNIT 1587.5          // places are 1/576 inch in the file; so many EMU
enum { TX_TITLE, TX_BODY, TX_NOTES, TX_OTHER = 4, TX_CBODY, TX_CTITLE, TX_HALF, TX_QUARTER, TX_KINDS = 9 };

struct cur {  // reads one number after the other
    struct cut c;
    size_t at;
};
static u32 n16(struct cur *c) { return c->at += 2, g16(c->c, c->at - 2); }
static u32 n32(struct cur *c) { return c->at += 4, g32(c->c, c->at - 4); }

// what is said about a paragraph and about letters; the bits of mask say which fields count
struct pf {
    u32 mask, col;
    u16 flags, ch, font, al, tabs;
    int size, line, before, after, left, first;
    int ntab;
    struct {
        i16 at;
        u16 how;
    } tab[RD_TABS];
};
enum {
    PF_ON = 1,
    PF_FONT = 0x10,
    PF_COL = 0x20,
    PF_SIZE = 0x40,
    PF_CHAR = 0x80,
    PF_LEFT = 0x100,
    PF_FIRST = 0x400,
    PF_AL = 0x800,
    PF_LINE = 0x1000,
    PF_BEFORE = 0x2000,
    PF_AFTER = 0x4000,
    PF_DEFTAB = 0x8000,
    PF_TABS = 0x100000
};
struct cf {
    u32 mask, col;
    u16 style, font;
    int size, pos;
};
enum { CF_FONT = 0x10000, CF_SIZE = 0x20000, CF_COL = 0x40000, CF_POS = 0x80000 };
struct lev {
    struct pf p;
    struct cf c;
};
struct sty {
    bool have;
    struct lev l[5];
};

struct part {  // a part of the package that is being written: its text and what it refers to
    struct str x, rels;
    int n;
};

struct master {
    u32 id, up;  // up: the main master that a title master belongs to, 0: this is a main one
    struct cut c, draw;
    u32 col[8];
    struct sty t[TX_KINDS];
    int flags;
    int w[4];  // place of the text: left, top, right, bottom
    int no;    // of the main ones, from 1
};

struct slide97 {
    u32 id;
    struct cut c, texts;  // the texts that stand in the outline
};

struct ppt {
    struct ole *o;
    struct cut s;  // the stream with everything
    u32 *at;       // where the objects with these numbers begin
    int nat;
    struct cut doc, env;
    struct arts arts;
    struct props dgg;  // properties of shapes that say nothing themselves
    struct zipf *z;
    struct master *m;
    int nm, nmain;
    struct slide97 *sl, *no;
    int nsl, nno;
    char (*font)[33];
    int nfont;
    struct sty other;
    struct {
        u32 id;
        int slide;  // from 1, or 0: url
        char *url;
    } *link;
    int nlink;
    struct {
        u32 no;
        char ext[8];
    } *pic;
    int npic, uid, w, h;
    const u32 *col;            // the colours of the slide that is being written
    const struct master *now;  // and its master
    struct cut p9;             // more about the paragraphs of the outline
    int lost, depth;
    char hf[3][256];     // date, header, footer for all slides
    int hflags, no_now;  // no_now: number of the slide that is being written
    bool numbers;
};

static void pesc(struct str *o, const char *s) { xsafe(o, s, -1); }

// ---- properties of text --------------------------------------------------------------------------
static struct pf pf_read(struct cur *c) {
    struct pf p = { .mask = n32(c) };
    u32 m = p.mask;
    if (m & 15) p.flags = n16(c);
    if (m & PF_CHAR) p.ch = n16(c);
    if (m & PF_FONT) p.font = n16(c);
    if (m & PF_SIZE) p.size = (i16)n16(c);
    if (m & PF_COL) p.col = n32(c);
    if (m & PF_AL) p.al = n16(c);
    if (m & PF_LINE) p.line = (i16)n16(c);
    if (m & PF_BEFORE) p.before = (i16)n16(c);
    if (m & PF_AFTER) p.after = (i16)n16(c);
    if (m & PF_LEFT) p.left = (i16)n16(c);
    if (m & PF_FIRST) p.first = (i16)n16(c);
    if (m & PF_DEFTAB) p.tabs = n16(c);
    if (m & PF_TABS)
        for (int n = n16(c), i = 0; i < n && c->at < c->c.n; i++) {
            int at = (i16)n16(c), how = n16(c);
            if (p.ntab < RD_TABS) p.tab[p.ntab].at = at, p.tab[p.ntab++].how = how;
        }
    if (m & 0x10000) n16(c);
    if (m & 0xE0000) n16(c);
    if (m & 0x200000) n16(c);
    return p;
}

static struct cf cf_read(struct cur *c) {
    struct cf f = { .mask = n32(c) };
    u32 m = f.mask;
    if (m & 0xFFFF) f.style = n16(c);
    if (m & CF_FONT) f.font = n16(c);
    if (m & 0x200000) n16(c);
    if (m & 0x400000) {
        int ansi = n16(c);
        if (!(m & CF_FONT)) f.font = ansi, f.mask |= CF_FONT;
    }
    if (m & 0x800000) n16(c);
    if (m & CF_SIZE) f.size = n16(c);
    if (m & CF_COL) f.col = n32(c);
    if (m & CF_POS) f.pos = (i16)n16(c);
    return f;
}

static void pf_over(struct pf *a, const struct pf *b) {  // what b says counts
    u32 m = b->mask;
    a->flags = (a->flags & ~(m & 15)) | (b->flags & m & 15);
    if (m & PF_CHAR) a->ch = b->ch;
    if (m & PF_FONT) a->font = b->font;
    if (m & PF_SIZE) a->size = b->size;
    if (m & PF_COL) a->col = b->col;
    if (m & PF_AL) a->al = b->al;
    if (m & PF_LINE) a->line = b->line;
    if (m & PF_BEFORE) a->before = b->before;
    if (m & PF_AFTER) a->after = b->after;
    if (m & PF_LEFT) a->left = b->left;
    if (m & PF_FIRST) a->first = b->first;
    if (m & PF_DEFTAB) a->tabs = b->tabs;
    if (m & PF_TABS) a->ntab = b->ntab, memcpy(a->tab, b->tab, sizeof(a->tab));
    a->mask |= m;
}

static void cf_over(struct cf *a, const struct cf *b) {
    u32 m = b->mask;
    a->style = (a->style & ~(m & 0xFFFF)) | (b->style & m & 0xFFFF);
    if (m & CF_FONT) a->font = b->font;
    if (m & CF_SIZE) a->size = b->size;
    if (m & CF_COL) a->col = b->col;
    if (m & CF_POS) a->pos = b->pos;
    a->mask |= m;
}

static void sty_read(struct sty *s, struct cut c, int kind) {  // the looks of the levels of one kind of text
    struct cur q = { c, 0 };
    int n = MIN(n16(&q), 5);
    for (int i = 0; i < n && q.at < c.n; i++) {
        if (kind >= TX_CBODY) n16(&q);
        struct pf p = pf_read(&q);
        struct cf f = cf_read(&q);
        if (i && !s->have) s->l[i] = s->l[i - 1];
        pf_over(&s->l[i].p, &p);
        cf_over(&s->l[i].c, &f);
    }
    for (int i = MAX(n, 1); i < 5 && !s->have; i++) s->l[i] = s->l[i - 1];
    s->have = true;
}

static u32 rgb_of(u32 v) { return (v & 255) << 16 | (v & 0xFF00) | (v >> 16 & 255); }

static u32 col_text(const struct ppt *x, u32 v) {
    int k = v >> 24;
    return k == 0xFE ? rgb_of(v) : k < 8 ? x->col[k] : NONE;
}

struct shp;
static u32 prop(const struct ppt *x, const struct shp *s, int id, u32 other);

static u32 col_art(const struct ppt *x, const struct shp *s, u32 v, int depth) {  // a colour of a drawing
    int f = v >> 24;
    if (f & 8) return x->col[v & 7];
    if (f & 0x10) {
        static const u16 W[] = { 0x181, 0x1C0, 0x1C0, 0x201, 0x181, 0x183, 0x1C2, 0x181 };
        int k = v & 255, how = v >> 8 & 15, by = v >> 16 & 255;
        if (k < 0xF0 || depth > 2) return k == 5 ? 0xFFFFFF : k == 8 ? 0 : 0x808080;
        u32 c = col_art(x, s, prop(x, s, W[k & 7], 0xFFFFFF), depth + 1);
        int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
        if (how == 1) r = r * by / 255, g = g * by / 255, b = b * by / 255;
        if (how == 2) r = 255 - (255 - r) * by / 255, g = 255 - (255 - g) * by / 255, b = 255 - (255 - b) * by / 255;
        return r << 16 | g << 8 | b;
    }
    return rgb_of(v);
}

// ---- shapes --------------------------------------------------------------------------------------
struct shp {
    struct cut c;
    int type, flags;
    u32 id;
    struct props p[3];
    double x, y, w, h;   // in the units of what it stands in
    bool placed, inner;  // inner: of a group, in its own units
    int ph, size;        // place holder
    struct cut data, text;
};

static struct shp shp_of(struct cut c) {
    struct shp s = { .c = c };
    struct orec r;
    static const int T[] = { 0xF00B, 0xF121, 0xF122 };
    while (orec_next(&c, &r)) {
        for (int k = 0; k < 3; k++)
            if (r.type == T[k] && !s.p[k].n) s.p[k] = (struct props){ r.c, r.inst };
        if (r.type == 0xF00A) s.type = r.inst, s.id = g32(r.c, 0), s.flags = g32(r.c, 4);
        double e[4];
        if (r.type == 0xF00F) {
            for (int i = 0; i < 4; i++) e[i] = g32s(r.c, 4 * i);
            s.x = MIN(e[0], e[2]), s.y = MIN(e[1], e[3]), s.w = fabs(e[2] - e[0]), s.h = fabs(e[3] - e[1]),
            s.placed = s.inner = true;
        } else if (r.type == 0xF010) {  // top, left, right, bottom
            for (int i = 0; i < 4; i++) e[i] = r.c.n >= 16 ? g32s(r.c, 4 * i) : g16s(r.c, 2 * i);
            s.x = MIN(e[1], e[2]), s.y = MIN(e[0], e[3]), s.w = fabs(e[2] - e[1]), s.h = fabs(e[3] - e[0]),
            s.placed = true;
        } else if (r.type == 0xF011) s.data = r.c;
        else if (r.type == 0xF00D) s.text = r.c;
    }
    struct orec q;
    if (orec_find(s.data, 0x0BC3, &q)) s.ph = g8(q.c, 4), s.size = g8(q.c, 5);
    return s;
}

static bool own(const struct shp *s, int id, u32 *v) {
    for (int k = 0; s && k < 3; k++)
        if (s->p[k].n && prop_get(&s->p[k], id, v)) return true;
    return false;
}

static u32 prop(const struct ppt *x, const struct shp *s, int id, u32 other) {
    u32 v;
    return own(s, id, &v) || prop_get(&x->dgg, id, &v) ? v : other;
}

static struct cut bytes_of(const struct shp *s, int id) {
    for (int k = 0; k < 3; k++) {
        struct cut c = s->p[k].n ? prop_data(&s->p[k], id) : (struct cut){ NULL, 0 };
        if (c.n) return c;
    }
    return (struct cut){ NULL, 0 };
}

// a yes or no: bit n of the property, which counts when bit n + 16 is set
static bool yes(const struct ppt *x, const struct shp *s, int id, int n, bool other) {
    u32 v;
    if (own(s, id, &v) && v >> (n + 16) & 1) return v >> n & 1;
    if (prop_get(&x->dgg, id, &v) && v >> (n + 16) & 1) return v >> n & 1;
    return other;
}
static bool said(const struct shp *s, int id, int n) {
    u32 v;
    return own(s, id, &v) && v >> (n + 16) & 1;
}

static int rel_add(struct part *p, const char *type, const char *target, bool outside) {
    putf(&p->rels,
        "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/%s\" Target=\"",
        ++p->n, type);
    pesc(&p->rels, target);
    put(&p->rels, outside ? "\" TargetMode=\"External\"/>" : "\"/>", -1);
    return p->n;
}

static void part_end(struct ppt *x, struct part *p, const char *dir, const char *name) {
    char n[200];
    snprintf(n, sizeof(n), "ppt/%s/%s.xml", dir, name);
    zip_part(x->z, n, p->x.b, p->x.n);
    struct str r = { 0 };
    put(&r, "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", -1);
    if (p->rels.n) put(&r, p->rels.b, p->rels.n);
    put(&r, "</Relationships>", -1);
    snprintf(n, sizeof(n), "ppt/%s/_rels/%s.xml.rels", dir, name);
    zip_part(x->z, n, r.b, r.n);
    free(p->rels.b);
    *p = (struct part){ 0 };
}

static u8 *pic_make(void *arg, int i, size_t *n) {
    struct ppt *x = arg;
    char ext[8];
    return art_at(&x->arts, x->pic[i].no, n, ext);
}

static int pic_rel(struct ppt *x, struct part *p, u32 no) {  // 0: there is no such picture
    int i = 0;
    while (i < x->npic && x->pic[i].no != no) i++;
    if (i == x->npic) {
        if (x->npic >= 5000) return 0;
        x->pic = realloc(x->pic, (x->npic + 1) * sizeof(*x->pic));
        x->pic[i].no = no;
        if (!art_name(&x->arts, no, x->pic[i].ext)) *x->pic[i].ext = 0;
        x->npic++;
        if (*x->pic[i].ext) zip_lazy(x->z, sfmt("ppt/media/image%d.%s", i + 1, x->pic[i].ext), pic_make, x, i);
    }
    return *x->pic[i].ext ? rel_add(p, "image", sfmt("../media/image%d.%s", i + 1, x->pic[i].ext), false) : 0;
}

static void solid(struct str *o, u32 c, u32 alpha) {
    if (alpha < 0xFFFF)
        putf(o, "<a:solidFill><a:srgbClr val=\"%06X\"><a:alpha val=\"%.0f\"/></a:srgbClr></a:solidFill>", c,
            alpha * 100000.0 / 65536);
    else putf(o, "<a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill>", c);
}

static u32 half_way(u32 a, u32 b) {
    return ((a >> 16 & 255) + (b >> 16 & 255)) / 2 << 16 | ((a >> 8 & 255) + (b >> 8 & 255)) / 2 << 8 |
        ((a & 255) + (b & 255)) / 2;
}

static void fill_out(struct ppt *x, struct part *p, const struct shp *s) {
    struct str *o = &p->x;
    if (!yes(x, s, 0x1BF, 4, true)) {
        put(o, "<a:noFill/>", -1);
        return;
    }
    int kind = prop(x, s, 0x180, 0);
    u32 a = col_art(x, s, prop(x, s, 0x181, 0xFFFFFF), 0), b = col_art(x, s, prop(x, s, 0x183, 0xFFFFFF), 0),
        al = prop(x, s, 0x182, 65536), no;
    if (kind == 9) a = x->col[0], kind = 0;
    if ((kind == 2 || kind == 3) && own(s, 0x186, &no) && no) {
        int r = pic_rel(x, p, no);
        if (r) {
            putf(o, "<a:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", r);
            return;
        }
    }
    if (kind == 1) solid(o, half_way(a, b), al);
    else if (kind >= 4 && kind <= 8) {
        struct cut l = bytes_of(s, 0x197);  // more than two colours: the first and the last one
        int n = g16(l, 0);
        if (n >= 2 && l.n >= 6 + 8 * (size_t)n)
            a = col_art(x, s, g32(l, 6), 0), b = col_art(x, s, g32(l, 6 + 8 * (n - 1)), 0);
        int focus = (int)prop(x, s, 0x18C, 0), ang = (90 + (i16)(prop(x, s, 0x18B, 0) >> 16)) % 360;
        if (ang < 0) ang += 360;
        put(o, "<a:gradFill><a:gsLst>", -1);
        if (abs(focus) > 25 && abs(focus) < 75) {
            u32 e = focus > 0 ? a : b, m = focus > 0 ? b : a;
            putf(o,
                "<a:gs pos=\"0\"><a:srgbClr val=\"%06X\"/></a:gs><a:gs pos=\"50000\"><a:srgbClr val=\"%06X\"/></a:gs><a:gs pos=\"100000\"><a:srgbClr val=\"%06X\"/></a:gs>",
                e, m, e);
        } else {
            u32 e = focus ? a : b, m = focus ? b : a;
            putf(o,
                "<a:gs pos=\"0\"><a:srgbClr val=\"%06X\"/></a:gs><a:gs pos=\"100000\"><a:srgbClr val=\"%06X\"/></a:gs>",
                e, m);
        }
        putf(o, "</a:gsLst><a:lin ang=\"%d\" scaled=\"0\"/></a:gradFill>", ang * 60000);
    } else solid(o, a, al);
}

static void line_out(struct ppt *x, struct str *o, const struct shp *s, const char *tag) {
    if (!yes(x, s, 0x1FF, 3, s->type != 75)) {
        putf(o, "<a:%s><a:noFill/></a:%s>", tag, tag);
        return;
    }
    static const char *const D[] = { "solid", "sysDash", "sysDot", "sysDashDot", "sysDashDotDot", "dot", "dash",
        "lgDash", "dashDot", "lgDashDot", "lgDashDotDot" },
                             *const E[] = { "none", "triangle", "stealth", "diamond", "oval", "arrow" };
    u32 dash = prop(x, s, 0x1CE, 0), from = prop(x, s, 0x1D0, 0), to = prop(x, s, 0x1D1, 0);
    putf(o, "<a:%s w=\"%u\">", tag, MIN(prop(x, s, 0x1CB, 9525), 2000000));
    solid(o, col_art(x, s, prop(x, s, 0x1C0, 0), 0), prop(x, s, 0x1C1, 65536));
    if (dash && dash < LEN(D)) putf(o, "<a:prstDash val=\"%s\"/>", D[dash]);
    if (from && from < LEN(E)) putf(o, "<a:headEnd type=\"%s\"/>", E[from]);
    if (to && to < LEN(E)) putf(o, "<a:tailEnd type=\"%s\"/>", E[to]);
    putf(o, "</a:%s>", tag);
}

static const char *const GEO[203] = { "rect", "rect", "roundRect", "ellipse", "diamond", "triangle", "rtTriangle",
    "parallelogram", "trapezoid", "hexagon", "octagon", "plus", "star5", "rightArrow", "rightArrow", "homePlate",
    "cube", "wedgeRoundRectCallout", "star16", "arc", "line", "plaque", "can", "donut", "rect", "rect", "rect", "rect",
    "rect", "rect", "rect", "rect", "straightConnector1", "bentConnector2", "bentConnector3", "bentConnector4",
    "bentConnector5", "curvedConnector2", "curvedConnector3", "curvedConnector4", "curvedConnector5", "callout1",
    "callout2", "callout3", "accentCallout1", "accentCallout2", "accentCallout3", "borderCallout1", "borderCallout2",
    "borderCallout3", "accentBorderCallout1", "accentBorderCallout2", "accentBorderCallout3", "ribbon", "ribbon2",
    "chevron", "pentagon", "noSmoking", "star8", "star16", "star32", "wedgeRectCallout", "wedgeRoundRectCallout",
    "wedgeEllipseCallout", "wave", "foldedCorner", "leftArrow", "downArrow", "upArrow", "leftRightArrow", "upDownArrow",
    "irregularSeal1", "irregularSeal2", "lightningBolt", "heart", "rect", "quadArrow", "leftArrowCallout",
    "rightArrowCallout", "upArrowCallout", "downArrowCallout", "leftRightArrowCallout", "upDownArrowCallout",
    "quadArrowCallout", "bevel", "leftBracket", "rightBracket", "leftBrace", "rightBrace", "leftUpArrow", "bentUpArrow",
    "bentArrow", "star24", "stripedRightArrow", "notchedRightArrow", "blockArc", "smileyFace", "verticalScroll",
    "horizontalScroll", "circularArrow", "circularArrow", "uturnArrow", "curvedRightArrow", "curvedLeftArrow",
    "curvedUpArrow", "curvedDownArrow", "cloudCallout", "ellipseRibbon", "ellipseRibbon2", "flowChartProcess",
    "flowChartDecision", "flowChartInputOutput", "flowChartPredefinedProcess", "flowChartInternalStorage",
    "flowChartDocument", "flowChartMultidocument", "flowChartTerminator", "flowChartPreparation",
    "flowChartManualInput", "flowChartManualOperation", "flowChartConnector", "flowChartPunchedCard",
    "flowChartPunchedTape", "flowChartSummingJunction", "flowChartOr", "flowChartCollate", "flowChartSort",
    "flowChartExtract", "flowChartMerge", "flowChartOfflineStorage", "flowChartOnlineStorage", "flowChartMagneticTape",
    "flowChartMagneticDisk", "flowChartMagneticDrum", "flowChartDisplay", "flowChartDelay",
    [176] = "flowChartAlternateProcess", "flowChartOffpageConnector", "callout1", "accentCallout1", "borderCallout1",
    "accentBorderCallout1", "leftRightUpArrow", "sun", "moon", "bracketPair", "bracePair", "star4", "doubleWave",
    "actionButtonBlank", "actionButtonHome", "actionButtonHelp", "actionButtonInformation", "actionButtonForwardNext",
    "actionButtonBackPrevious", "actionButtonEnd", "actionButtonBeginning", "actionButtonReturn",
    "actionButtonDocument", "actionButtonSound", "actionButtonMovie", "rect", "rect" };
static const char *geo_of(int type) { return type >= 0 && type < LEN(GEO) && GEO[type] ? GEO[type] : "rect"; }

// the yellow handles: the old program counts them in 1/21600 of the box, the new one in parts of the shorter side or of
// the box
static void handles(struct ppt *x, struct str *o, const struct shp *s) {
    double a[2] = { 0, 0 }, side = MAX(MIN(s->w, s->h), 1), kw = s->w / side, kh = s->h / side;
    u32 v;
    bool has[2] = { false, false };
    for (int i = 0; i < 2; i++)
        if (own(s, 0x147 + i, &v)) a[i] = (int)v / 21600.0, has[i] = true;
    int n = 0;
    double r[2];
    if (!has[0] && !has[1]) return;
    switch (s->type) {
    case 2:
    case 5:
    case 9:
    case 10:
    case 11:
    case 16:
    case 21:
    case 23:
    case 84:
    case 183:
    case 184:
    case 185:
    case 186: r[n++] = a[0] * (s->type == 9 || s->type == 23 ? kw : 1); break;
    case 7: r[n++] = a[0] * kw; break;
    case 8: r[n++] = a[0] * kw; break;
    case 22: r[n++] = a[0] * kh; break;
    case 15:
    case 55: r[n++] = (1 - a[0]) * kw; break;
    case 13:
    case 93:
    case 94: r[0] = 1 - 2 * (has[1] ? a[1] : .25), r[1] = (1 - (has[0] ? a[0] : .75)) * kw, n = 2; break;
    case 66: r[0] = 1 - 2 * (has[1] ? a[1] : .25), r[1] = (has[0] ? a[0] : .25) * kw, n = 2; break;
    case 67: r[0] = 1 - 2 * (has[1] ? a[1] : .25), r[1] = (1 - (has[0] ? a[0] : .75)) * kh, n = 2; break;
    case 68: r[0] = 1 - 2 * (has[1] ? a[1] : .25), r[1] = (has[0] ? a[0] : .25) * kh, n = 2; break;
    case 69: r[0] = 1 - 2 * (has[1] ? a[1] : .25), r[1] = (has[0] ? a[0] : .2) * kw, n = 2; break;
    case 70: r[0] = 1 - 2 * (has[0] ? a[0] : .25), r[1] = (has[1] ? a[1] : .2) * kh, n = 2; break;
    case 17:
    case 61:
    case 62:
    case 63:
    case 106: r[0] = (has[0] ? a[0] : .0625) - .5, r[1] = (has[1] ? a[1] : 1.2) - .5, n = 2; break;
    case 187:
    case 58:
    case 18:
    case 59:
    case 60:
    case 92: r[n++] = .5 - a[0]; break;
    case 85:
    case 86: r[n++] = a[0] * kh; break;
    case 87:
    case 88: r[0] = (has[0] ? a[0] : .0833) * kh, r[1] = has[1] ? a[1] : .5, n = 2; break;
    case 34:
    case 38: r[n++] = a[0]; break;
    default: return;
    }
    for (int i = 0; i < n; i++)
        putf(o, "<a:gd name=\"adj%s\" fmla=\"val %.0f\"/>",
            n == 1  ? s->type == 34 || s->type == 38 ? "1" : ""
                : i ? "2"
                    : "1",
            clampf(r[i], -20, 20) * 100000);
}

static bool path_out(struct str *o, const struct shp *s, const struct ppt *x) {  // a drawn outline
    struct cut v = bytes_of(s, 0x145), g = bytes_of(s, 0x146);
    int nv = g16(v, 0), size = g16(v, 4), ng = g16(g, 0), at = 0;
    double l = (int)prop(x, s, 0x140, 0), t = (int)prop(x, s, 0x141, 0), r = (int)prop(x, s, 0x142, 21600),
           b = (int)prop(x, s, 0x143, 21600);
    if (size == 0xFFF0) size = 4;
    if ((size != 4 && size != 8) || nv < 2 || r <= l || b <= t || v.n < 6 + (size_t)nv * size) return false;
#define PX(i) ((size == 4 ? g16s(v, 6 + 4 * (i)) : g32s(v, 6 + 8 * (i))) - l)
#define PY(i) ((size == 4 ? g16s(v, 8 + 4 * (i)) : g32s(v, 10 + 8 * (i))) - t)
    putf(o, "<a:custGeom><a:pathLst><a:path w=\"%.0f\" h=\"%.0f\">", r - l, b - t);
    bool open = false;
    for (int i = 0; i < ng; i++) {
        u32 q = g16(g, 6 + 2 * i);
        int kind = q >> 13, n = q & 0x1FFF;
        if (kind == 2 || (!open && kind < 2 && at < nv)) {
            if (at < nv) putf(o, "<a:moveTo><a:pt x=\"%.0f\" y=\"%.0f\"/></a:moveTo>", PX(at), PY(at));
            at++, open = true;
            if (kind == 2) continue;
        }
        if (kind == 0)
            for (int k = 0; k < MAX(n, 1) && at < nv; k++, at++)
                putf(o, "<a:lnTo><a:pt x=\"%.0f\" y=\"%.0f\"/></a:lnTo>", PX(at), PY(at));
        else if (kind == 1)
            for (int k = 0; k < MAX(n, 1) && at + 2 < nv; k++, at += 3)
                putf(o,
                    "<a:cubicBezTo><a:pt x=\"%.0f\" y=\"%.0f\"/><a:pt x=\"%.0f\" y=\"%.0f\"/><a:pt x=\"%.0f\" y=\"%.0f\"/></a:cubicBezTo>",
                    PX(at), PY(at), PX(at + 1), PY(at + 1), PX(at + 2), PY(at + 2));
        else if (kind == 3) put(o, "<a:close/>", -1), open = false;
        else if (kind == 4) open = false;
    }
    if (!ng)
        for (int i = 0; i < nv; i++)
            putf(o,
                i ? "<a:lnTo><a:pt x=\"%.0f\" y=\"%.0f\"/></a:lnTo>"
                  : "<a:moveTo><a:pt x=\"%.0f\" y=\"%.0f\"/></a:moveTo>",
                PX(i), PY(i));
    put(o, "</a:path></a:pathLst></a:custGeom>", -1);
#undef PX
#undef PY
    return true;
}

// ---- text ----------------------------------------------------------------------------------------
struct text {
    int kind, n;
    struct cut s, looks, ruler, more;
    bool one;
    struct {
        int a, b;
        u32 link;
        int jump;
    } l[64];
    int nl;
    struct {
        int at, kind;
    } f[16];
    int nf;
};
static u32 letter(const struct text *t, int i) { return t->one ? g8(t->s, i) : g16(t->s, 2 * i); }

static int jump_of(struct cut c) {  // 0: none or an address; 1 next 2 back 3 first 4 last
    int act = g8(c, 8), j = g8(c, 10);
    return act == 3 && j >= 1 && j <= 4 ? j : 0;
}

static struct text text_of(struct cut c, int no) {  // text no of these records
    struct text t = { .kind = -1 };
    struct orec r;
    struct cut info = { NULL, 0 };
    for (int k = -1; orec_next(&c, &r);) {
        if (r.type == 0x0F9F) k++;
        if (k > no || (k >= 0 && r.type == 0x03F3)) break;
        if (k < no) continue;
        switch (r.type) {
        case 0x0F9F: t.kind = MIN(g32(r.c, 0), 8); break;
        case 0x0FA0: t.s = r.c, t.n = r.c.n / 2, t.one = false; break;
        case 0x0FA8: t.s = r.c, t.n = r.c.n, t.one = true; break;
        case 0x0FA1: t.looks = r.c; break;
        case 0x0FA6: t.ruler = r.c; break;
        case 0x0FF2: {
            struct orec q;
            info = orec_find(r.c, 0x0FF3, &q) && !r.inst ? q.c : (struct cut){ NULL, 0 };
            break;
        }
        case 0x0FDF:
            if (info.n && t.nl < LEN(t.l)) {
                t.l[t.nl].a = g32(r.c, 0), t.l[t.nl].b = g32(r.c, 4);
                t.l[t.nl].link = g32(info, 4), t.l[t.nl++].jump = jump_of(info);
            }
            info.n = 0;
            break;
        case 0x0FD8:
        case 0x0FF7:
        case 0x0FF8:
        case 0x0FF9:
        case 0x0FFA:
        case 0x1015:
            if (t.nf < LEN(t.f)) t.f[t.nf].at = g32(r.c, 0), t.f[t.nf++].kind = r.type;
            break;
        }
    }
    return t;
}

static const char *font_of(const struct ppt *x, int i) {
    return i >= 0 && i < x->nfont && *x->font[i] ? x->font[i] : "Arial";
}

static void spacing(struct str *o, const char *tag, int v) {
    if (v >= 0) putf(o, "<a:%s><a:spcPct val=\"%d\"/></a:%s>", tag, MIN(v, 2000) * 1000, tag);
    else putf(o, "<a:%s><a:spcPts val=\"%d\"/></a:%s>", tag, MIN(-v, 8000) * 100 / 8, tag);
}

// p: what is to be said, all: with everything it stands on; num: scheme of automatic numbers or -1
static void ppr_out(struct ppt *x, struct str *o, const char *tag, const char *attr, const struct pf *p,
    const struct pf *all, int num, int start) {
    static const char *const A[] = { "l", "ctr", "r", "just", "dist", "just", "just" };
    putf(o, "<a:%s%s", tag, attr);
    if (p->mask & (PF_LEFT | PF_FIRST))
        putf(o, " marL=\"%.0f\" indent=\"%.0f\"", MAX(all->left, 0) * UNIT, (all->first - all->left) * UNIT);
    if (p->mask & PF_AL && p->al < LEN(A)) putf(o, " algn=\"%s\"", A[p->al]);
    if (p->mask & PF_DEFTAB && p->tabs) putf(o, " defTabSz=\"%.0f\"", p->tabs * UNIT);
    put(o, ">", 1);
    if (p->mask & PF_LINE) spacing(o, "lnSpc", p->line);
    if (p->mask & PF_BEFORE) spacing(o, "spcBef", p->before);
    if (p->mask & PF_AFTER) spacing(o, "spcAft", p->after);
    bool on = all->flags & PF_ON;
    if (num >= 0) {
        static const char *const N[] = { "alphaLcPeriod", "alphaUcPeriod", "arabicParenR", "arabicPeriod",
            "romanLcParenBoth", "romanLcParenR", "romanLcPeriod", "romanUcPeriod", "alphaLcParenBoth", "alphaLcParenR",
            "alphaUcParenBoth", "alphaUcParenR", "arabicParenBoth", "arabicPlain", "romanUcParenBoth",
            "romanUcParenR" };
        putf(o, "<a:buAutoNum type=\"%s\"", N[num < LEN(N) ? num : 3]);
        if (start > 1) putf(o, " startAt=\"%d\"", start);
        put(o, "/>", 2);
    } else if (p->mask & (PF_ON | PF_CHAR)) {
        if (!on) put(o, "<a:buNone/>", -1);
        else {
            u32 c = all->flags & 4 && all->mask & PF_COL ? col_text(x, all->col) : NONE,
                ch = all->ch ? all->ch : 0x2022;
            if (c != NONE) putf(o, "<a:buClr><a:srgbClr val=\"%06X\"/></a:buClr>", c);
            if (all->mask & PF_SIZE && all->size > 0) putf(o, "<a:buSzPct val=\"%d\"/>", all->size * 1000);
            const char *f = all->mask & PF_FONT ? font_of(x, all->font) : "Arial";
            put(o, "<a:buFont typeface=\"", -1);
            pesc(o, f);
            if (ch >= 0xF000 && ch < 0xF100) ch -= 0xF000;
            char b[8] = "";
            b[utf8_put(b, ch < 32 ? 0x2022 : ch)] = 0;
            put(o, "\"/><a:buChar char=\"", -1);
            pesc(o, b);
            put(o, "\"/>", 3);
        }
    }
    if (p->mask & PF_TABS && p->ntab) {
        static const char *const H[] = { "l", "ctr", "r", "dec" };
        put(o, "<a:tabLst>", -1);
        for (int i = 0; i < p->ntab; i++)
            putf(o, "<a:tab pos=\"%.0f\" algn=\"%s\"/>", MAX(p->tab[i].at, 0) * UNIT, H[p->tab[i].how & 3]);
        put(o, "</a:tabLst>", -1);
    }
}

static void rpr_out(struct ppt *x, struct part *p, const char *tag, const struct cf *f, u32 link, int jump) {
    struct str *o = &p->x;
    putf(o, "<a:%s", tag);
    if (f->mask & CF_SIZE && f->size) putf(o, " sz=\"%d\"", CLAMP(f->size, 1, 400) * 100);
    if (f->mask & 1) putf(o, " b=\"%d\"", f->style & 1);
    if (f->mask & 2) putf(o, " i=\"%d\"", f->style >> 1 & 1);
    if (f->mask & 4) putf(o, " u=\"%s\"", f->style & 4 ? "sng" : "none");
    if (f->mask & CF_POS && f->pos) putf(o, " baseline=\"%d\"", CLAMP(f->pos, -100, 100) * 1000);
    put(o, ">", 1);
    u32 c = f->mask & CF_COL ? col_text(x, f->col) : NONE;
    if (c != NONE) solid(o, c, 65536);
    if (f->mask & CF_FONT) {
        put(o, "<a:latin typeface=\"", -1);
        pesc(o, font_of(x, f->font));
        put(o, "\"/>", 3);
    }
    static const char *const J[] = { "", "nextslide", "previousslide", "firstslide", "lastslide" };
    if (jump) putf(o, "<a:hlinkClick r:id=\"\" action=\"ppaction://hlinkshowjump?jump=%s\"/>", J[jump]);
    for (int i = 0; link && !jump && i < x->nlink; i++)
        if (x->link[i].id == link) {
            if (x->link[i].slide)
                putf(o, "<a:hlinkClick r:id=\"rId%d\" action=\"ppaction://hlinksldjump\"/>",
                    rel_add(p, "slide", sfmt("../slides/slide%d.xml", x->link[i].slide), false));
            else if (x->link[i].url)
                putf(o, "<a:hlinkClick r:id=\"rId%d\"/>", rel_add(p, "hyperlink", x->link[i].url, true));
            break;
        }
    putf(o, "</a:%s>", tag);
}

static void levels_out(
    struct ppt *x, struct part *p, const char *tag, const struct sty *s) {  // <a:lstStyle> and what is like it
    putf(&p->x, "<%s>", tag);
    for (int i = 0; i < 9; i++) {
        const struct lev *l = &s->l[MIN(i, 4)];
        char t[16];
        snprintf(t, sizeof(t), "lvl%dpPr", i + 1);
        ppr_out(x, &p->x, t, "", &l->p, &l->p, -1, 0);
        struct cf f = l->c;
        rpr_out(x, p, "defRPr", &f, 0, 0);
        putf(&p->x, "</a:%s>", t);
    }
    putf(&p->x, "</%s>", tag);
}

static const struct sty *sty_of(const struct ppt *x, int kind) {  // of this kind of text on this slide
    const struct master *m = x->now;
    static const struct sty none;
    if (kind == TX_OTHER || kind < 0 || !m) return x->other.have ? &x->other : &none;
    if (kind < TX_KINDS && m->t[kind].have) return &m->t[kind];
    int up = kind == TX_CTITLE ? TX_TITLE : kind >= TX_CBODY ? TX_BODY : kind;
    return m->t[up].have ? &m->t[up] : &none;
}

struct num9 {  // automatic numbers: scheme or -1, first number
    int kind, start;
};
static int num_read(struct cut c, struct num9 *v, int most) {
    struct cur q = { c, 0 };
    int n = 0;
    while (q.at + 4 <= c.n && n < most) {
        u32 m = n32(&q);
        struct num9 a = { -1, 1 };
        bool has = false;
        if (m & 0x800000) n16(&q);
        if (m & 0x2000000) has = n16(&q) != 0;
        if (m & 0x1000000) a.kind = n16(&q), a.start = n16(&q);
        if (m & 0x2000000 && !has) a.kind = -1;
        else if (has && a.kind < 0) a.kind = 3;
        m = n32(&q);
        if (m & 0x100000) n32(&q);
        m = n32(&q);  // what is known about the language
        if (m & 1) n16(&q);
        if (m & 2) n16(&q);
        if (m & 4) n16(&q);
        if (m & 0x20) n32(&q);
        if (m & 0x40) n16(&q);
        if (m & 0x200) q.at += 4 + 4 * (size_t)MIN(n32(&q), 1000);
        v[n++] = a;
    }
    return n;
}

static struct cut tag9(struct cut c, int type) {  // the record of this type among the additions of PowerPoint 2000
    struct orec r, q, w;
    while (orec_next(&c, &r)) {
        if (r.type == 0x1388 || r.type == 0xF011) {
            struct cut k = tag9(r.c, type);
            if (k.n) return k;
        }
        if (r.type != 0x138A || !orec_find(r.c, 0x0FBA, &q) || !orec_find(r.c, 0x138B, &w)) continue;
        if (g16(q.c, 12) != '9') continue;
        struct cut d = w.c;
        while (orec_next(&d, &q))
            if (q.type == type) return q.c;
    }
    return (struct cut){ NULL, 0 };
}

static void words(struct str *o, const struct text *t, int a, int b) {
    put(o, "<a:t>", 5);
    for (int i = a; i < b; i++) {
        u32 c = letter(t, i);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < b) {
            u32 d = letter(t, i + 1);
            if (d >= 0xDC00 && d < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00), i++;
        }
        if (c < 32 && c != 9) continue;
        if (c >= 0xF000 && c < 0xF100) c -= 0xF000;
        char u[8];
        xsafe(o, u, utf8_put(u, c));
    }
    put(o, "</a:t>", 6);
}

static void paras_out(
    struct ppt *x, struct part *p, const struct text *t, const struct sty *base) {  // the <a:p> of a text
    struct str *o = &p->x;
    struct cur q = { t->looks, 0 };
    int np = 0, nc = 0;
    struct prun {
        int n, level;
        struct pf p;
    } *pr = NULL;
    struct krun {
        int n;
        struct cf c;
    } *cr = NULL;
    for (int sum = 0; sum < t->n + 1 && q.at + 10 <= q.c.n;) {
        pr = realloc(pr, (np + 1) * sizeof(*pr));
        pr[np].n = MIN(n32(&q), 1 << 24), pr[np].level = MIN(n16(&q), 4), pr[np].p = pf_read(&q);
        sum += pr[np++].n;
        if (!pr[np - 1].n) break;
    }
    for (int sum = 0; sum < t->n + 1 && q.at + 8 <= q.c.n;) {
        cr = realloc(cr, (nc + 1) * sizeof(*cr));
        cr[nc].n = MIN(n32(&q), 1 << 24), cr[nc].c = cf_read(&q);
        sum += cr[nc++].n;
        if (!cr[nc - 1].n) break;
    }
    struct num9 num[64];
    int nn = t->more.n ? num_read(t->more, num, LEN(num)) : 0;
    struct pf rule[5] = { 0 };  // a ruler moves the levels of this box
    if (t->ruler.n) {
        struct cur r = { t->ruler, 0 };
        u32 m = n32(&r);
        struct pf d = { 0 };
        if (m & 2) n16(&r);
        if (m & 1) d.tabs = n16(&r), d.mask |= PF_DEFTAB;
        if (m & 4) {
            for (int n = n16(&r), i = 0; i < n && r.at < r.c.n; i++) {
                int at = (i16)n16(&r), how = n16(&r);
                if (d.ntab < RD_TABS) d.tab[d.ntab].at = at, d.tab[d.ntab++].how = how;
            }
            if (d.ntab) d.mask |= PF_TABS;
        }
        for (int i = 0; i < 5; i++) {
            rule[i] = d;
            if (m >> (3 + i) & 1) rule[i].left = (i16)n16(&r), rule[i].mask |= PF_LEFT;
            if (m >> (8 + i) & 1) rule[i].first = (i16)n16(&r), rule[i].mask |= PF_FIRST;
        }
    }
    int ip = 0, ic = 0, pat = 0, cat = 0, was = -1, count = 0, wlevel = -1;  // pat, cat: where the current runs begin
    for (int a = 0; a <= t->n;) {
        int b = a;
        while (b < t->n && letter(t, b) != 13) b++;
        if (a == t->n && a) break;  // behind the last line end nothing follows
        while (ip < np && pat + pr[ip].n <= a) pat += pr[ip++].n;
        while (ic < nc && cat + cr[ic].n <= a) cat += cr[ic++].n;
        struct pf pp = { 0 }, all;
        int level = 0;
        if (ip < np) level = pr[ip].level;
        if (rule[level].mask) pp = rule[level];
        if (ip < np) pf_over(&pp, &pr[ip].p);
        all = base->l[level].p;
        pf_over(&all, &pp);
        int k = ic < nc && cr[ic].c.mask & 0x3C00 ? cr[ic].c.style >> 10 & 15 : 0, scheme = -1, start = 1;
        if (nn && k < nn && all.flags & PF_ON) scheme = num[k].kind, start = num[k].start;
        if (scheme >= 0) {
            if (scheme != was || level != wlevel) count = 0;
            if (count++) start = 1;
            was = scheme, wlevel = level;
        } else if (level <= wlevel) was = -1;
        char attr[24] = "";
        if (level) snprintf(attr, sizeof(attr), " lvl=\"%d\"", level);
        put(o, "<a:p>", 5);
        ppr_out(x, o, "pPr", attr, &pp, &all, scheme, start);
        put(o, "</a:pPr>", -1);
        for (int i = a; i < b;) {
            while (ic < nc && cat + cr[ic].n <= i) cat += cr[ic++].n;
            struct cf f = ic < nc ? cr[ic].c : (struct cf){ 0 };
            int e = MIN(b, ic < nc ? cat + cr[ic].n : b);
            u32 link = 0;
            int jump = 0, field = 0;
            for (int l = 0; l < t->nl; l++) {
                if (i >= t->l[l].a && i < t->l[l].b) link = t->l[l].link, jump = t->l[l].jump, e = MIN(e, t->l[l].b);
                else if (t->l[l].a > i) e = MIN(e, t->l[l].a);
            }
            for (int l = 0; l < t->nf; l++) {
                if (t->f[l].at == i) field = t->f[l].kind, e = i + 1;
                else if (t->f[l].at > i) e = MIN(e, t->f[l].at);
            }
            if (letter(t, i) == 11) {
                put(o, "<a:br>", -1);
                rpr_out(x, p, "rPr", &f, 0, 0);
                put(o, "</a:br>", -1);
                i++;
                continue;
            }
            for (int c = i; c < e; c++)
                if (letter(t, c) == 11) e = c;
            if (field) {
                time_t now = time(NULL);
                struct tm m;
                char day[64];
                localtime_r(&now, &m);
                strftime(day, sizeof(day), "%d/%m/%Y", &m);
                putf(o, field == 0x0FD8 ? "<a:fld type=\"slidenum\">" : "<a:r>");
                rpr_out(x, p, "rPr", &f, 0, 0);
                put(o, "<a:t>", 5);
                pesc(o,
                    field == 0x0FD8       ? x->no_now ? sfmt("%d", x->no_now) : "‹#›"
                        : field == 0x0FF9 ? x->hf[1]
                        : field == 0x0FFA ? x->hf[2]
                        : *x->hf[0]       ? x->hf[0]
                                          : day);
                put(o, field == 0x0FD8 ? "</a:t></a:fld>" : "</a:t></a:r>", -1);
            } else {
                put(o, "<a:r>", 5);
                rpr_out(x, p, "rPr", &f, link, jump);
                words(o, t, i, e);
                put(o, "</a:r>", 6);
            }
            i = e;
        }
        while (ic < nc && cat + cr[ic].n <= b) cat += cr[ic++].n;
        struct cf f = ic < nc ? cr[ic].c : (struct cf){ 0 };
        rpr_out(x, p, "endParaRPr", &f, 0, 0);
        put(o, "</a:p>", 6);
        a = b + 1;
        if (a > t->n) break;
    }
    free(pr);
    free(cr);
}

// holder: the text stands in a place of the layout, which knows how it looks
static void text_out(
    struct ppt *x, struct part *p, const struct shp *s, const struct text *t, bool holder, const char *tag) {
    struct str *o = &p->x;
    u32 v;
    putf(o, "<%s><a:bodyPr", tag);
    static const char *const I[] = { "lIns", "tIns", "rIns", "bIns" };
    for (int i = 0; i < 4; i++)
        if (own(s, 0x81 + i, &v)) putf(o, " %s=\"%d\"", I[i], CLAMP((int)v, 0, 20000000));
    if (own(s, 0x85, &v)) putf(o, " wrap=\"%s\"", v == 2 ? "none" : "square");
    if (own(s, 0x87, &v))
        putf(o, " anchor=\"%s\"%s",
            v % 3 == 1 && v < 6                        ? "ctr"
                : v == 2 || v == 5 || v == 7 || v == 9 ? "b"
                                                       : "t",
            v >= 3 && v != 6 && v != 7 ? " anchorCtr=\"1\"" : "");
    if (own(s, 0x88, &v) && v) putf(o, " vert=\"%s\"", v == 2 ? "vert270" : v == 4 ? "horz" : "vert");
    put(o, ">", 1);
    if (said(s, 0xBF, 1)) put(o, yes(x, s, 0xBF, 1, false) ? "<a:spAutoFit/>" : "<a:noAutofit/>", -1);
    put(o, "</a:bodyPr>", -1);
    const struct sty *b = sty_of(x, t->kind);
    bool as = holder ? t->kind >= TX_CBODY && b->have && b == &x->now->t[t->kind]
                     : t->kind >= 0 && t->kind != TX_OTHER && b->have;
    if (as) levels_out(x, p, "a:lstStyle", b);
    else put(o, "<a:lstStyle/>", -1);
    size_t was = o->n;
    if (t->n) paras_out(x, p, t, b);
    if (o->n == was) put(o, "<a:p/>", -1);
    putf(o, "</%s>", tag);
}

// ---- objects -------------------------------------------------------------------------------------
struct place {  // how the numbers of a group become places on the slide
    double x, y, kx, ky;
};

static void xfrm_out(struct str *o, const struct shp *s, const char *tag, bool frame, const double *ch) {
    double x = s->x, y = s->y, w = s->w, h = s->h, turn = 0;
    u32 v;
    if (own(s, 4, &v)) turn = fmod((int)v / 65536.0, 360);
    if (turn < 0) turn += 360;
    if (!frame && ((turn >= 45 && turn < 135) || (turn >= 225 && turn < 315))) {  // the box is that of the turned shape
        double cx = x + w / 2, cy = y + h / 2;
        x = cx - h / 2, y = cy - w / 2;
        double q = w;
        w = h, h = q;
    }
    putf(o, "<%s", tag);
    if (turn && !frame) putf(o, " rot=\"%.0f\"", turn * 60000);
    if (s->flags & 0x40) put(o, " flipH=\"1\"", -1);
    if (s->flags & 0x80) put(o, " flipV=\"1\"", -1);
    double k = s->inner ? 1 : UNIT;  // a group counts as it likes, sometimes in numbers that leave no room for more
    putf(o, "><a:off x=\"%.0f\" y=\"%.0f\"/><a:ext cx=\"%.0f\" cy=\"%.0f\"/>", x * k, y * k, w * k, h * k);
    if (ch) putf(o, "<a:chOff x=\"%.0f\" y=\"%.0f\"/><a:chExt cx=\"%.0f\" cy=\"%.0f\"/>", ch[0], ch[1], ch[2], ch[3]);
    putf(o, "</%s>", tag);
}

static void name_out(struct ppt *x, struct part *p, const struct shp *s, const char *kind) {  // <p:cNvPr>
    struct str *o = &p->x;
    struct cut n = bytes_of(s, 0x380), a = bytes_of(s, 0x381);
    char *u = n.n ? u16_text(n, 0, MIN(n.n / 2, 200)) : NULL, *w = a.n ? u16_text(a, 0, MIN(a.n / 2, 1000)) : NULL;
    putf(o, "<p:cNvPr id=\"%d\" name=\"", ++x->uid);
    pesc(o, u && *u ? u : kind);
    if (w && *w) {
        put(o, "\" descr=\"", -1);
        pesc(o, w);
    }
    put(o, "\">", 2);
    struct orec r, q;
    struct cut c = s->data;
    while (orec_next(&c, &r))
        if (r.type == 0x0FF2 && !r.inst && orec_find(r.c, 0x0FF3, &q)) {  // a click
            struct cf none = { 0 };
            size_t was = o->n;
            rpr_out(x, p, "rPr", &none, g32(q.c, 4), jump_of(q.c));
            char *l = o->b + was, *at = strstr(l, "<a:hlinkClick"), *end = at ? strstr(at, "/>") : NULL;
            size_t m = end ? end + 2 - at : 0;
            if (m) memmove(l, at, m);
            o->n = was + m, o->b[o->n] = 0;
            break;
        }
    put(o, "</p:cNvPr>", -1);
    free(u);
    free(w);
}

static struct text shape_text(struct ppt *x, const struct shp *s, const struct slide97 *sl) {
    struct orec r;
    struct text t = { .kind = -1 };
    if (!s->text.n) return t;
    t = text_of(s->text, 0);
    if (sl && orec_find(s->text, 0x0F9E, &r)) {
        struct text u = text_of(sl->texts, g32(r.c, 0));
        if (u.kind >= 0) {
            if (!u.ruler.n) u.ruler = t.ruler;
            if (!u.nl) memcpy(u.l, t.l, sizeof(u.l)), u.nl = t.nl;
            struct cut c = x->p9;  // numbers of paragraphs: per slide and kind of text
            int hit = 0;
            while (orec_next(&c, &r)) {
                if (r.type == 0x0FAF) hit = g32(r.c, 0) == sl->id && (int)g32(r.c, 4) == u.kind;
                if (r.type == 0x0FAC && hit) {
                    u.more = r.c;
                    break;
                }
            }
            t = u;
        }
    }
    struct cut m = tag9(s->data, 0x0FAC);
    if (m.n) t.more = m;
    return t;
}

static const char *holder_of(int ph, int *no, bool master) {  // type and number of a place holder; NULL: none
    *no = 0;
    switch (ph) {
    case 1:
    case 13:
    case 17: return "title";
    case 3:
    case 15: return "ctrTitle";
    case 4:
    case 16: return *no = 1, "subTitle";
    case 2:
    case 14:
    case 18:
    case 19:
    case 20:
    case 21:
    case 22:
    case 23:
    case 24:
    case 25:
    case 26: return *no = 1, "body";
    case 7: return "dt";
    case 8: return "sldNum";
    case 9: return "ftr";
    }
    return NULL;
}

struct scene {
    const struct slide97 *sl;  // the slide, or NULL: a master
    bool master;
    int bodies;
    bool decor;    // only what is no place holder
    bool holders;  // and only these
};

static void table_out(struct ppt *x, struct part *p, const struct shp *g, struct cut kids, struct scene *sc);
static void shapes_out(struct ppt *x, struct part *p, struct cut c, struct scene *sc);

static void shape_out(struct ppt *x, struct part *p, const struct shp *s, struct scene *sc) {
    struct str *o = &p->x;
    if (s->flags & (8 | 0x400) || !s->placed) return;  // deleted, the background
    int no = 0;
    const char *hold = holder_of(s->ph, &no, sc->master);
    if (sc->master && s->ph == 10) return;
    struct text t = shape_text(x, s, sc->sl);
    if (sc->master && !hold && t.nf == 1 && t.f[0].kind == 0x0FD8 && t.n < 4)
        hold = "sldNum", x->numbers = true;  // a number that is no place holder
    if (hold ? sc->decor : sc->holders) return;
    if (yes(x, s, 0x3BF, 1, false) && said(s, 0x3BF, 1)) return;  // hidden
    u32 pib = 0;
    own(s, 0x104, &pib);
    struct orec r;
    if (orec_find(s->data, 0x0FF1, &r) || orec_find(s->data, 0x1014, &r)) x->lost |= PL_ANIM;
    if (pib && !(hold && t.n)) {
        int id = pic_rel(x, p, pib);
        if (!id) {
            x->lost |= PL_DRAWINGS;
            return;
        }
        put(o, "<p:pic><p:nvPicPr>", -1);
        name_out(x, p, s, "Picture");
        putf(o, "<p:cNvPicPr/><p:nvPr/></p:nvPicPr><p:blipFill><a:blip r:embed=\"rId%d\"/>", id);
        u32 v;
        static const char *const K[] = { "t", "b", "l", "r" };
        put(o, "<a:srcRect", -1);
        for (int i = 0; i < 4; i++)
            if (own(s, 0x100 + i, &v) && v) putf(o, " %s=\"%.0f\"", K[i], (int)v * 100000.0 / 65536);
        put(o, "/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>", -1);
        xfrm_out(o, s, "a:xfrm", false, NULL);
        put(o, "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>", -1);
        if (said(s, 0x1FF, 3) && yes(x, s, 0x1FF, 3, false)) line_out(x, o, s, "ln");
        put(o, "</p:spPr></p:pic>", -1);
        return;
    }
    struct cut art = bytes_of(s, 0xC0);  // letters as a picture: at least what they say
    if (hold && no && !sc->master) no = ++sc->bodies;
    bool solidly =
        !hold || sc->master;  // on slides a place holder looks like its layout unless it says something itself
    put(o, "<p:sp><p:nvSpPr>", -1);
    name_out(x, p, s, hold ? "Place" : geo_of(s->type));
    put(o, "<p:cNvSpPr/><p:nvPr>", -1);
    if (hold) putf(o, no ? "<p:ph type=\"%s\" idx=\"%d\"/>" : "<p:ph type=\"%s\"/>", hold, no);
    put(o, "</p:nvPr></p:nvSpPr><p:spPr>", -1);
    xfrm_out(o, s, "a:xfrm", false, NULL);
    if (!(s->type == 0 || s->type == 100) || !path_out(o, s, x)) {
        putf(o, "<a:prstGeom prst=\"%s\"><a:avLst>", geo_of(s->type));
        handles(x, o, s);
        put(o, "</a:avLst></a:prstGeom>", -1);
    }
    bool text_only = s->type == 202 || art.n > 2;
    bool line_like = s->type == 20 || (s->type >= 32 && s->type <= 40);
    if (art.n > 2 && !said(s, 0x1BF, 4)) put(o, "<a:noFill/><a:ln><a:noFill/></a:ln>", -1);
    else {
        if (line_like) put(o, "<a:noFill/>", -1);
        else if (art.n > 2) put(o, "<a:noFill/>", -1);
        else if (said(s, 0x1BF, 4) || (solidly && !text_only && !hold)) fill_out(x, p, s);
        else if (text_only) put(o, "<a:noFill/>", -1);
        if (art.n <= 2 && (said(s, 0x1FF, 3) || (solidly && !text_only && !hold))) line_out(x, o, s, "ln");
        else if (text_only) put(o, "<a:ln><a:noFill/></a:ln>", -1);
        if (yes(x, s, 0x23F, 1, false) && said(s, 0x23F, 1))
            putf(o,
                "<a:effectLst><a:outerShdw blurRad=\"40000\" dist=\"38100\" dir=\"2700000\"><a:srgbClr val=\"%06X\"/></a:outerShdw></a:effectLst>",
                col_art(x, s, prop(x, s, 0x201, 0x808080), 0));
    }
    put(o, "</p:spPr>", -1);
    if (art.n > 2) {
        char *w = u16_text(art, 0, MIN(art.n / 2, 2000));
        u32 c = col_art(x, s, prop(x, s, 0x181, 0), 0), size = prop(x, s, 0xC3, 36 << 16) >> 16;
        put(o, "<p:txBody><a:bodyPr wrap=\"none\" anchor=\"ctr\"><a:normAutofit/></a:bodyPr><a:lstStyle/>", -1);
        for (char *a = w; *a;) {
            int n = strcspn(a, "\r\n");
            putf(o, "<a:p><a:pPr algn=\"ctr\"/><a:r><a:rPr sz=\"%d\">",
                CLAMP((int)MIN(size, s->h / 8 * .75), 8, 200) * 100);
            solid(o, c, 65536);
            put(o, "</a:rPr><a:t>", -1);
            xsafe(o, a, n);
            put(o, "</a:t></a:r></a:p>", -1);
            a += n + (a[n] != 0);
        }
        put(o, "<a:p/>", *w ? 0 : -1);
        put(o, "</p:txBody>", -1);
        free(w);
    } else if (s->text.n || hold) text_out(x, p, s, &t, hold != NULL, "p:txBody");
    put(o, "</p:sp>", -1);
}

static void shapes_out(struct ppt *x, struct part *p, struct cut c, struct scene *sc) {  // the shapes and groups in c
    struct str *o = &p->x;
    struct orec r;
    if (++x->depth < 20)
        for (int n = 0; orec_next(&c, &r) && n < 20000; n++) {
            if (r.type == 0xF004) {
                struct shp s = shp_of(r.c);
                shape_out(x, p, &s, sc);
            }
            if (r.type != 0xF003) continue;
            struct orec head, f;
            struct cut kids = r.c;
            if (!orec_next(&kids, &head) || head.type != 0xF004) continue;
            struct shp g = shp_of(head.c);
            if (!g.placed || g.flags & 8 || sc->holders) continue;
            u32 tab = 0;
            if (own(&g, 0x39F, &tab) && tab & 1) {
                table_out(x, p, &g, kids, sc);
                continue;
            }
            double ch[4] = { g.x, g.y, g.w, g.h };
            if (orec_find(head.c, 0xF009, &f))
                ch[0] = g32s(f.c, 0), ch[1] = g32s(f.c, 4), ch[2] = (double)g32s(f.c, 8) - ch[0],
                ch[3] = (double)g32s(f.c, 12) - ch[1];
            put(o, "<p:grpSp><p:nvGrpSpPr>", -1);
            name_out(x, p, &g, "Group");
            put(o, "<p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr>", -1);
            xfrm_out(o, &g, "a:xfrm", false, ch);
            put(o, "</p:grpSpPr>", -1);
            shapes_out(x, p, kids, sc);
            put(o, "</p:grpSp>", -1);
        }
    x->depth--;
}

static int edge_put(double *v, int n, double at, int most) {  // sorted places without doubles
    int i = 0;
    while (i < n && v[i] < at - 6) i++;
    if (i < n && fabs(v[i] - at) <= 6) return n;
    if (n == most) return n;
    memmove(v + i + 1, v + i, (n - i) * sizeof(*v));
    v[i] = at;
    return n + 1;
}
static int edge_at(const double *v, int n, double at) {
    int k = 0;
    for (int i = 1; i < n; i++)
        if (fabs(v[i] - at) < fabs(v[k] - at)) k = i;
    return k;
}

static void table_out(struct ppt *x, struct part *p, const struct shp *g, struct cut kids, struct scene *sc) {
    enum { COLS = 33, ROWS = 201 };
    struct str *o = &p->x;
    double cx[COLS], cy[ROWS];
    int nx = 0, ny = 0, n = 0;
    struct shp *v = NULL, line = { 0 };
    struct orec r;
    while (orec_next(&kids, &r)) {
        if (r.type != 0xF004) continue;
        struct shp s = shp_of(r.c);
        if (!s.placed || s.flags & 8) continue;
        if (s.type == 20 || (s.type >= 32 && s.type <= 40)) {
            if (!line.placed && yes(x, &s, 0x1FF, 3, true)) line = s;
            continue;
        }
        v = realloc(v, (n + 1) * sizeof(*v));
        v[n++] = s;
        nx = edge_put(cx, nx, s.x, COLS), nx = edge_put(cx, nx, s.x + s.w, COLS);
        ny = edge_put(cy, ny, s.y, ROWS), ny = edge_put(cy, ny, s.y + s.h, ROWS);
    }
    if (nx < 2 || ny < 2) {
        free(v);
        return;
    }
    int cols = nx - 1, rows = ny - 1;
    int *in = calloc(rows * cols, sizeof(int));  // which cell covers a field, from 1
    for (int i = 0; i < n; i++) {
        int a = edge_at(cx, nx, v[i].x), b = MAX(edge_at(cx, nx, v[i].x + v[i].w), a + 1), c = edge_at(cy, ny, v[i].y),
            d = MAX(edge_at(cy, ny, v[i].y + v[i].h), c + 1);
        for (int q = c; q < d && q < rows; q++)
            for (int k = a; k < b && k < cols; k++)
                if (!in[q * cols + k]) in[q * cols + k] = i + 1;
    }
    put(o, "<p:graphicFrame><p:nvGraphicFramePr>", -1);
    name_out(x, p, g, "Table");
    put(o, "<p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>", -1);
    xfrm_out(o, g, "p:xfrm", true, NULL);
    put(o,
        "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr/><a:tblGrid>",
        -1);
    double kx = g->w / MAX(cx[nx - 1] - cx[0], 1), ky = g->h / MAX(cy[ny - 1] - cy[0], 1);
    for (int k = 0; k < cols; k++) putf(o, "<a:gridCol w=\"%.0f\"/>", (cx[k + 1] - cx[k]) * kx * UNIT);
    put(o, "</a:tblGrid>", -1);
    for (int q = 0; q < rows; q++) {
        putf(o, "<a:tr h=\"%.0f\">", (cy[q + 1] - cy[q]) * ky * UNIT);
        for (int k = 0; k < cols; k++) {
            int i = in[q * cols + k];
            bool left = k && i && in[q * cols + k - 1] == i, up = q && i && in[(q - 1) * cols + k] == i;
            int w = 1, h = 1;
            while (i && k + w < cols && in[q * cols + k + w] == i) w++;
            while (i && q + h < rows && in[(q + h) * cols + k] == i) h++;
            put(o, "<a:tc", -1);
            if (left) put(o, " hMerge=\"1\"", -1);
            else if (w > 1) putf(o, " gridSpan=\"%d\"", w);
            if (up) put(o, " vMerge=\"1\"", -1);
            else if (h > 1) putf(o, " rowSpan=\"%d\"", h);
            put(o, ">", 1);
            if (!i || left || up) {
                put(o, "<a:txBody><a:bodyPr/><a:lstStyle/><a:p/></a:txBody><a:tcPr/></a:tc>", -1);
                continue;
            }
            const struct shp *s = &v[i - 1];
            struct text t = shape_text(x, s, sc->sl);
            text_out(x, p, s, &t, false, "a:txBody");
            u32 a = prop(x, s, 0x87, 0), m;
            put(o, "<a:tcPr", -1);
            static const char *const M[] = { "marL", "marT", "marR", "marB" };
            for (int e = 0; e < 4; e++)
                if (own(s, 0x81 + e, &m)) putf(o, " %s=\"%d\"", M[e], CLAMP((int)m, 0, 20000000));
            putf(o, " anchor=\"%s\">", a == 1 || a == 4 ? "ctr" : a == 2 || a == 5 ? "b" : "t");
            static const char *const L[] = { "lnL", "lnR", "lnT", "lnB" };
            for (int e = 0; e < 4 && line.placed; e++) line_out(x, o, &line, L[e]);
            fill_out(x, p, s);
            put(o, "</a:tcPr></a:tc>", -1);
        }
        put(o, "</a:tr>", -1);
    }
    put(o, "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>", -1);
    free(in);
    free(v);
}

// ---- parts of the presentation -------------------------------------------------------------------
#define NSP \
    " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define TREE "<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>"

static struct cut drawing_of(struct cut c) {  // the container 0xF002
    struct orec r, q;
    return orec_find(c, 0x040C, &r) && orec_find(r.c, 0xF002, &q) ? q.c : (struct cut){ NULL, 0 };
}

static struct cut shapes_of(struct cut d) {  // the shapes themselves, without the frame around all
    struct orec r, q;
    if (!orec_find(d, 0xF003, &r)) return (struct cut){ NULL, 0 };
    struct cut c = r.c;
    return orec_next(&c, &q) ? c : (struct cut){ NULL, 0 };
}

static void ground_out(struct ppt *x, struct part *p, struct cut d) {  // <p:bg>
    struct orec r;
    while (orec_next(&d, &r)) {
        if (r.type != 0xF004) continue;
        struct shp s = shp_of(r.c);
        if (!(s.flags & 0x400)) continue;
        put(&p->x, "<p:bg><p:bgPr>", -1);
        size_t was = p->x.n;
        fill_out(x, p, &s);
        if (!strcmp(p->x.b + was, "<a:noFill/>")) p->x.n = was, p->x.b[was] = 0, solid(&p->x, x->col[0], 65536);
        put(&p->x, "<a:effectLst/></p:bgPr></p:bg>", -1);
        return;
    }
}

static void colours(struct cut c, u32 *col, const u32 *other) {
    struct orec r;
    memcpy(col, other, 32);
    while (orec_next(&c, &r))
        if (r.type == 0x07F0 && r.inst == 1 && r.c.n >= 32) {
            for (int i = 0; i < 8; i++) col[i] = rgb_of(g32(r.c, 4 * i));
            return;
        }
}

static void holder_out(struct part *p, const char *type, int idx, const double *box) {
    putf(&p->x, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"Place\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"%s\"", 900 + idx,
        type);
    if (idx) putf(&p->x, " idx=\"%d\"", idx);
    put(&p->x, "/></p:nvPr></p:nvSpPr><p:spPr>", -1);
    if (box)
        putf(&p->x, "<a:xfrm><a:off x=\"%.0f\" y=\"%.0f\"/><a:ext cx=\"%.0f\" cy=\"%.0f\"/></a:xfrm>", box[0] * UNIT,
            box[1] * UNIT, box[2] * UNIT, box[3] * UNIT);
    put(&p->x, "</p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p/></p:txBody></p:sp>", -1);
}

enum { LY_TITLE, LY_TEXT, LY_TWO, LY_ONLY, LY_BLANK, LAYOUTS };

static void master_out(struct ppt *x, struct master *m) {
    char n[60];
    struct part p = { 0 };
    x->col = m->col, x->now = m;
    put(&p.x, "<p:sldMaster" NSP "><p:cSld>", -1);
    ground_out(x, &p, m->draw);
    put(&p.x, TREE, -1);
    struct scene sc = { .master = true };
    shapes_out(x, &p, shapes_of(m->draw), &sc);
    put(&p.x,
        "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/><p:sldLayoutIdLst>",
        -1);
    for (int i = 0; i < LAYOUTS; i++)
        putf(&p.x, "<p:sldLayoutId id=\"%d\" r:id=\"rId%d\"/>", 1000 + m->no * 10 + i,
            rel_add(&p, "slideLayout", sfmt("../slideLayouts/slideLayout%d.xml", m->no * 10 + i), false));
    put(&p.x, "</p:sldLayoutIdLst><p:txStyles>", -1);
    levels_out(x, &p, "p:titleStyle", sty_of(x, TX_TITLE));
    levels_out(x, &p, "p:bodyStyle", sty_of(x, TX_BODY));
    levels_out(x, &p, "p:otherStyle", sty_of(x, TX_OTHER));
    put(&p.x, "</p:txStyles></p:sldMaster>", -1);
    rel_add(&p, "theme", sfmt("../theme/theme%d.xml", m->no), false);
    snprintf(n, sizeof(n), "slideMaster%d", m->no);
    part_end(x, &p, "slideMasters", n);
    // the theme: bg1 tx1 bg2 tx2 and so on; the old programs knew eight colours
    const u32 *c = m->col;
    static const char *const S[] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5",
        "accent6", "hlink", "folHlink" };
    u32 v[12] = { c[1], c[0], c[3], c[2], c[4], c[5], half_way(c[4], c[0]), half_way(c[4], c[1]), half_way(c[5], c[0]),
        half_way(c[5], c[1]), c[6], c[7] };
    struct str o = { 0 };
    put(&o,
        "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Design\"><a:themeElements><a:clrScheme name=\"Design\">",
        -1);
    for (int i = 0; i < 12; i++) putf(&o, "<a:%s><a:srgbClr val=\"%06X\"/></a:%s>", S[i], v[i], S[i]);
    const struct sty *t = sty_of(x, TX_TITLE), *b = sty_of(x, TX_BODY);
    put(&o, "</a:clrScheme><a:fontScheme name=\"Design\"><a:majorFont><a:latin typeface=\"", -1);
    pesc(&o, font_of(x, t->l[0].c.font));
    put(&o, "\"/></a:majorFont><a:minorFont><a:latin typeface=\"", -1);
    pesc(&o, font_of(x, b->l[0].c.font));
    put(&o, "\"/></a:minorFont></a:fontScheme></a:themeElements></a:theme>", -1);
    zip_part(x->z, sfmt("ppt/theme/theme%d.xml", m->no), o.b, o.n);
    // layouts
    const struct master *tm = NULL;
    for (int i = 0; i < x->nm && !tm; i++)
        if (x->m[i].up == m->id) tm = &x->m[i];
    static const char *const NAME[] = { "Title slide", "Title and text", "Two columns", "Title only", "Blank" },
                             *const TYPE[] = { "title", "obj", "twoObj", "titleOnly", "blank" };
    double *w = (double[4]){ m->w[0], m->w[1], m->w[2] - m->w[0], m->w[3] - m->w[1] };
    for (int i = 0; i < LAYOUTS; i++) {
        bool other = i == LY_TITLE && tm;
        putf(&p.x, "<p:sldLayout" NSP " type=\"%s\"%s><p:cSld name=\"%s\">", TYPE[i],
            other ? " showMasterSp=\"0\"" : "", NAME[i]);
        if (other) {
            x->col = tm->col;
            if (!(tm->flags & 4)) ground_out(x, &p, tm->draw);
        }
        put(&p.x, TREE, -1);
        if (other) {
            struct scene s2 = { .master = true };
            shapes_out(x, &p, shapes_of(tm->draw), &s2);
            x->col = m->col;
        } else {
            if (i == LY_TITLE) {
                double a[4] = { x->w * .075, x->h * .31, x->w * .85, x->h * .215 },
                       b2[4] = { x->w * .15, x->h * .567, x->w * .7, x->h * .255 };
                holder_out(&p, "ctrTitle", 0, a);
                holder_out(&p, "subTitle", 1, b2);
            } else if (i != LY_BLANK) holder_out(&p, "title", 0, NULL);
            if (i == LY_TEXT) holder_out(&p, "body", 1, w[2] > 0 ? w : NULL);
            if (i == LY_TWO) {
                double a[4] = { w[0], w[1], w[2] * .49, w[3] }, b2[4] = { w[0] + w[2] * .51, w[1], w[2] * .49, w[3] };
                holder_out(&p, "body", 1, a);
                holder_out(&p, "body", 2, b2);
            }
        }
        put(&p.x, "</p:spTree></p:cSld></p:sldLayout>", -1);
        rel_add(&p, "slideMaster", sfmt("../slideMasters/slideMaster%d.xml", m->no), false);
        snprintf(n, sizeof(n), "slideLayout%d", m->no * 10 + i);
        part_end(x, &p, "slideLayouts", n);
    }
}

static void foot_read(struct cut c, int inst, char hf[3][256], int *flags) {
    struct orec r, q;
    while (orec_next(&c, &r)) {
        if (r.type != 0x0FD9 || (inst >= 0 && r.inst != inst)) continue;
        if (orec_find(r.c, 0x0FDA, &q)) *flags = g16(q.c, 2);
        struct cut k = r.c;
        while (orec_next(&k, &q))
            if (q.type == 0x0FBA && q.inst < 3) {
                char *s = u16_text(q.c, 0, q.c.n / 2);
                snprintf(hf[q.inst], 256, "%s", s);
                free(s);
            }
        return;
    }
}

static void slide_out(struct ppt *x, int k) {
    struct slide97 *s = &x->sl[k];
    struct part p = { 0 };
    x->no_now = k + 1;
    struct orec at = { 0 }, r;
    orec_find(s->c, 0x03EF, &at);
    u32 mid = g32(at.c, 12), nid = g32(at.c, 16);
    int flags = at.c.n ? g16(at.c, 20) : 7;
    struct master *m = &x->m[0], *up;
    for (int i = 0; i < x->nm; i++)
        if (x->m[i].id == mid) m = &x->m[i];
    up = m;
    for (int i = 0; m->up && i < x->nm; i++)
        if (x->m[i].id == m->up) up = &x->m[i];
    u32 col[8];
    colours(s->c, col, m->col);
    if (flags & 2) memcpy(col, m->col, 32);
    x->col = col, x->now = up;
    struct cut d = drawing_of(s->c), sh = shapes_of(d), c = sh;
    int title = 0, body = 0, centre = 0, no;
    while (orec_next(&c, &r))
        if (r.type == 0xF004) {
            struct shp q = shp_of(r.c);
            const char *h = holder_of(q.ph, &no, false);
            if (!h || q.flags & 8) continue;
            title += !strcmp(h, "title"), centre += !strcmp(h, "ctrTitle"), body += no > 0;
        }
    int lay = m->up || centre ? LY_TITLE : body > 1 ? LY_TWO : body ? LY_TEXT : title ? LY_ONLY : LY_BLANK;
    struct orec inf = { 0 };
    bool info = orec_find(s->c, 0x03F9, &inf);
    int sf = info ? g16(inf.c, 10) : 0;
    putf(&p.x, "<p:sld" NSP "%s%s><p:cSld>", sf & 4 ? " show=\"0\"" : "", flags & 1 ? "" : " showMasterSp=\"0\"");
    if (!(flags & 4)) ground_out(x, &p, d);
    put(&p.x, TREE, -1);
    struct scene sc = { .sl = s };
    shapes_out(x, &p, sh, &sc);
    char hf[3][256];
    int hflags = x->hflags;
    memcpy(hf, x->hf, sizeof(hf));
    foot_read(s->c, -1, hf, &hflags);
    if (hflags & 8 || x->numbers)
        put(&p.x,
            "<p:sp><p:nvSpPr><p:cNvPr id=\"990\" name=\"Number\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"sldNum\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:p><a:fld type=\"slidenum\"><a:t>1</a:t></a:fld></a:p></p:txBody></p:sp>",
            -1);
    if (hflags & 32 && *hf[2]) {
        put(&p.x,
            "<p:sp><p:nvSpPr><p:cNvPr id=\"991\" name=\"Footer\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"ftr\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:p><a:r><a:t>",
            -1);
        pesc(&p.x, hf[2]);
        put(&p.x, "</a:t></a:r></a:p></p:txBody></p:sp>", -1);
    }
    put(&p.x, "</p:spTree></p:cSld>", -1);
    int kind = g8(inf.c, 9), dir = g8(inf.c, 8);
    if (info && (kind || sf & 0x400)) {
        static const char *const T[] = { "cut", "random", "blinds", "checker", "cover", "dissolve", "fade", "pull",
            "randomBar", "strips", "wipe", "zoom", [13] = "split", [17] = "diamond", "plus", "wedge", "push", "comb",
            "newsflash", "fade", [26] = "wheel", "circle" };
        putf(&p.x, "<p:transition spd=\"%s\"", g8(inf.c, 12) == 0 ? "slow" : g8(inf.c, 12) == 1 ? "med" : "fast");
        if (sf & 0x400) putf(&p.x, " advTm=\"%d\"", CLAMP(g32s(inf.c, 0), 0, 86400000));
        put(&p.x, ">", 1);
        if (kind && kind < LEN(T) && T[kind]) putf(&p.x, "<p:%s/>", T[kind]);
        put(&p.x, "</p:transition>", -1);
        (void)dir;
    }
    put(&p.x, "</p:sld>", -1);
    rel_add(&p, "slideLayout", sfmt("../slideLayouts/slideLayout%d.xml", up->no * 10 + lay), false);
    for (int i = 0; nid && i < x->nno; i++) {
        if (x->no[i].id != nid) continue;
        rel_add(&p, "notesSlide", sfmt("../notesSlides/notesSlide%d.xml", k + 1), false);
        struct part q = { 0 };
        put(&q.x, "<p:notes" NSP "><p:cSld>" TREE, -1);
        struct cut ns = shapes_of(drawing_of(x->no[i].c));
        while (orec_next(&ns, &r)) {
            if (r.type != 0xF004) continue;
            struct shp h = shp_of(r.c);
            struct text t = shape_text(x, &h, &x->no[i]);
            if (!t.n || (h.ph != 12 && h.ph != 6 && t.kind != TX_NOTES)) continue;
            t.looks.n = 0;  // plain words
            put(&q.x,
                "<p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr/><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/>",
                -1);
            static const struct sty none;
            paras_out(x, &q, &t, &none);
            put(&q.x, "</p:txBody></p:sp>", -1);
            break;
        }
        put(&q.x, "</p:spTree></p:cSld></p:notes>", -1);
        part_end(x, &q, "notesSlides", sfmt("notesSlide%d", k + 1));
        break;
    }
    part_end(x, &p, "slides", sfmt("slide%d", k + 1));
}

// ---- the file ------------------------------------------------------------------------------------
static struct cut object(const struct ppt *x, u32 no, int *type) {  // the contents of object no
    struct orec r;
    if (no >= (u32)x->nat || x->at[no] == NONE) return (struct cut){ NULL, 0 };
    struct cut c = part_of(x->s, x->at[no], SIZE_MAX);
    if (!orec_next(&c, &r)) return (struct cut){ NULL, 0 };
    if (type) *type = r.type;
    return r.c;
}

static void list_read(struct ppt *x, int inst, struct slide97 **v, int *n) {  // slides, masters or notes
    struct orec r, q;
    struct cut c = x->doc;
    while (orec_next(&c, &r)) {
        if (r.type != 0x0FF0 || r.inst != inst) continue;
        struct cut l = r.c;
        while (orec_next(&l, &q)) {
            if (q.type != 0x03F3 || *n >= 5000) continue;
            struct slide97 s = { .id = g32(q.c, 12), .texts = l };
            int type = 0;
            s.c = object(x, g32(q.c, 0), &type);
            if (!s.c.n) continue;
            struct cut e = l;  // up to the next slide
            struct orec t;
            while (orec_next(&e, &t) && t.type != 0x03F3) s.texts.n = t.c.b + t.c.n - s.texts.b;
            *v = realloc(*v, (*n + 1) * sizeof(**v));
            (*v)[(*n)++] = s;
        }
    }
}

static void ppt_free(struct ppt *x) {
    zip_close(x->z);
    ole_close(x->o);
    for (int i = 0; i < x->nlink; i++) free(x->link[i].url);
    free(x->link), free(x->at), free(x->m), free(x->sl), free(x->no), free(x->font), free(x->pic);
    free(x);
}

int ppt97_load(struct deck *d, const u8 *b, size_t n, char *err, int en) {
    struct ppt *x = calloc(1, sizeof(*x));
    if (!(x->o = ole_open(b, n))) {
        free(x);
        snprintf(err, en, "The file is damaged.");
        return -1;
    }
    const char *in = ole_get(x->o, "PP97_DUALSTORAGE/PowerPoint Document").n ? "PP97_DUALSTORAGE/" : "";
    struct cut user = ole_get(x->o, sfmt("%sCurrent User", in));
    x->s = ole_get(x->o, sfmt("%sPowerPoint Document", in));
    x->z = zip_made();
    const char *why = NULL;
    if (ole_get(x->o, "EncryptedPackage").n || g32(user, 12) == 0xF3D1C4DF)
        why = "This file is protected with a password. Save it without one in the program that made it.";
    else if (!x->s.n)
        why = ole_get(x->o, "PP40").n || ole_get(x->o, "Slide_x0020_Show").n
            ? "This presentation was made by PowerPoint 95 or older, which cannot be read here."
            : "There is no presentation in this file.";
    u32 at = g32(user, 16), docno = 0;
    if (!why && (at + 8 > x->s.n || g16(x->s, at + 2) != 0x0FF5)) {  // look for the last one
        at = NONE;
        for (size_t i = 0; i + 8 <= x->s.n; i += 8 + (size_t)g32(x->s, i + 4))
            if (g16(x->s, i + 2) == 0x0FF5) at = i;
        if (at == NONE) why = "The file is damaged.";
    }
    for (int k = 0; !why && k < 5000; k++) {  // from the newest change back to the first
        struct cut e = part_of(x->s, at, SIZE_MAX);
        struct orec r;
        if (!orec_next(&e, &r) || r.type != 0x0FF5) break;
        if (!k) docno = g32(r.c, 16);
        struct cut dir = part_of(x->s, g32(r.c, 12), SIZE_MAX);
        struct orec q;
        if (r.c.n >= 32 && g32(r.c, 28) && r.c.n < 40 && r.c.n > 28 && g16(x->s, at + 4) == 32)
            why = "This file is protected with a password. Save it without one in the program that made it.";
        if (orec_next(&dir, &q) && q.type == 0x1772)
            for (size_t i = 0; i + 4 <= q.c.n;) {
                u32 h = g32(q.c, i), id = h & 0xFFFFF, m = h >> 20;
                i += 4;
                for (u32 c = 0; c < m && i + 4 <= q.c.n; c++, i += 4) {
                    if ((int)(id + c) >= x->nat) {
                        int to = id + c + 1;
                        if (to > 1 << 20) break;
                        x->at = realloc(x->at, to * sizeof(u32));
                        for (int z = x->nat; z < to; z++) x->at[z] = NONE;
                        x->nat = to;
                    }
                    if (x->at[id + c] == NONE) x->at[id + c] = g32(q.c, i);
                }
            }
        u32 back = g32(r.c, 8);
        if (!back || back >= at) break;
        at = back;
    }
    int type = 0;
    if (!why) x->doc = object(x, docno, &type);
    struct orec r, q;
    if (!why && (type != 0x03E8 || !orec_find(x->doc, 0x03E9, &r))) why = "The file is damaged.";
    if (why) {
        snprintf(err, en, "%s", why);
        ppt_free(x);
        return -1;
    }
    x->w = CLAMP(g32s(r.c, 0), 576, 32000), x->h = CLAMP(g32s(r.c, 4), 576, 32000);
    static const u32 PLAIN[8] = { 0xFFFFFF, 0, 0x808080, 0, 0xBBE0E3, 0x333399, 0x009999, 0x99CC00 };
    if (orec_find(x->doc, 0x03F2, &r)) x->env = r.c;
    struct cut c = x->env;
    while (orec_next(&c, &r)) {
        if (r.type == 0x0FA3 && r.inst == TX_OTHER) sty_read(&x->other, r.c, TX_OTHER);
        if (r.type != 0x07D5) continue;
        struct cut f = r.c;
        while (orec_next(&f, &q)) {
            if (q.type != 0x0FB7 || q.inst > 1000) continue;
            if (q.inst >= x->nfont) {
                x->font = realloc(x->font, (q.inst + 1) * sizeof(*x->font));
                memset(x->font + x->nfont, 0, (q.inst + 1 - x->nfont) * sizeof(*x->font));
                x->nfont = q.inst + 1;
            }
            char *s = u16_text(q.c, 0, 32);
            snprintf(x->font[q.inst], 33, "%s", s);
            free(s);
        }
    }
    if (orec_find(x->doc, 0x040B, &r) && orec_find(r.c, 0xF000, &q)) {
        struct orec s;
        if (orec_find(q.c, 0xF001, &s)) x->arts.store = s.c;
        if (orec_find(q.c, 0xF00B, &s)) x->dgg = (struct props){ s.c, s.inst };
    }
    x->arts.more = ole_get(x->o, sfmt("%sPictures", in));
    x->p9 = (struct cut){ NULL, 0 };
    c = x->doc;
    while (orec_next(&c, &r))
        if (r.type == 0x07D0) {  // the list that holds the additions
            struct cut k = tag9(r.c, 0x0FAE);
            if (k.n) x->p9 = k;
        }
    foot_read(x->doc, 3, x->hf, &x->hflags);
    struct slide97 *ms = NULL;
    int nms = 0;
    list_read(x, 1, &ms, &nms);
    list_read(x, 0, &x->sl, &x->nsl);
    list_read(x, 2, &x->no, &x->nno);
    for (int i = 0; i < nms && x->nm < 60; i++) {
        struct master m = { .id = ms[i].id, .c = ms[i].c, .draw = drawing_of(ms[i].c) };
        if (orec_find(m.c, 0x03EF, &r)) m.up = g32(r.c, 12), m.flags = g16(r.c, 20);
        colours(m.c, m.col, PLAIN);
        c = m.c;
        while (orec_next(&c, &r))
            if (r.type == 0x0FA3 && r.inst < TX_KINDS) {
                struct sty *t = &m.t[r.inst];
                int from = r.inst == TX_CTITLE ? TX_TITLE : r.inst >= TX_CBODY ? TX_BODY : -1;
                if (from >= 0 && m.t[from].have) *t = m.t[from];
                sty_read(t, r.c, r.inst);
            }
        c = shapes_of(m.draw);
        while (orec_next(&c, &r))
            if (r.type == 0xF004) {
                struct shp s = shp_of(r.c);
                if (s.ph == 2) m.w[0] = s.x, m.w[1] = s.y, m.w[2] = s.x + s.w, m.w[3] = s.y + s.h;
            }
        if (!m.up) m.no = ++x->nmain;
        x->m = realloc(x->m, (x->nm + 1) * sizeof(m));
        x->m[x->nm++] = m;
    }
    free(ms);
    for (int i = 0; i < x->nm; i++) {  // a title master whose main one is missing stands for itself
        bool there = !x->m[i].up;
        for (int k = 0; k < x->nm; k++) there |= k != i && !x->m[k].up && x->m[k].id == x->m[i].up;
        if (!there) x->m[i].up = 0, x->m[i].no = ++x->nmain;
        if (x->m[i].up && x->m[i].flags & 2)
            for (int k = 0; k < x->nm; k++)
                if (x->m[k].id == x->m[i].up) memcpy(x->m[i].col, x->m[k].col, 32);
    }
    if (!x->nm) {
        x->m = calloc(1, sizeof(*x->m));
        memcpy(x->m[0].col, PLAIN, 32);
        x->m[0].no = x->nm = x->nmain = 1;
    }
    if (orec_find(x->doc, 0x0409, &r)) {  // addresses
        c = r.c;
        while (orec_next(&c, &q)) {
            struct orec a;
            if (q.type != 0x0FD7 || !orec_find(q.c, 0x0FD3, &a)) continue;
            x->link = realloc(x->link, (x->nlink + 1) * sizeof(*x->link));
            x->link[x->nlink].id = g32(a.c, 0), x->link[x->nlink].slide = 0, x->link[x->nlink].url = NULL;
            struct cut k = q.c;
            char *where = NULL, *to = NULL;
            while (orec_next(&k, &a))
                if (a.type == 0x0FBA && (a.inst == 1 || a.inst == 3)) {
                    char **o = a.inst == 1 ? &to : &where;
                    free(*o);
                    *o = u16_text(a.c, 0, MIN(a.c.n / 2, 2000));
                }
            if (to && *to) x->link[x->nlink].url = to, to = NULL;
            else if (where)
                for (int i = 0; i < x->nsl; i++)
                    if (x->sl[i].id == strtoul(where, NULL, 10)) x->link[x->nlink].slide = i + 1;
            free(to), free(where);
            x->nlink++;
        }
    }
    struct part p = { 0 };
    putf(&p.x, "<p:presentation" NSP "><p:sldMasterIdLst>");
    for (int i = 0; i < x->nmain; i++)
        putf(&p.x, "<p:sldMasterId id=\"%d\" r:id=\"rId%d\"/>", 100 + i,
            rel_add(&p, "slideMaster", sfmt("slideMasters/slideMaster%d.xml", i + 1), false));
    put(&p.x, "</p:sldMasterIdLst><p:sldIdLst>", -1);
    for (int i = 0; i < x->nsl; i++)
        putf(&p.x, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + i,
            rel_add(&p, "slide", sfmt("slides/slide%d.xml", i + 1), false));
    putf(&p.x, "</p:sldIdLst><p:sldSz cx=\"%.0f\" cy=\"%.0f\"/>", x->w * UNIT, x->h * UNIT);
    x->col = x->m[0].col, x->now = &x->m[0];
    if (x->other.have) levels_out(x, &p, "p:defaultTextStyle", &x->other);
    put(&p.x, "</p:presentation>", -1);
    zip_part(x->z, "ppt/presentation.xml", p.x.b, p.x.n);
    struct str rl = { 0 };
    putf(&rl,
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">%s</Relationships>",
        p.rels.b ? p.rels.b : "");
    free(p.rels.b);
    zip_part(x->z, "ppt/_rels/presentation.xml.rels", rl.b, rl.n);
    for (int i = 0; i < x->nm; i++)
        if (!x->m[i].up) master_out(x, &x->m[i]);
    for (int i = 0; i < x->nsl; i++) slide_out(x, i);
    int k = pptx_load(d, x->z, err, en);
    if (!k) {
        d->lost |= x->lost;
        ole_info(x->o, d->title, sizeof(d->title), d->author, sizeof(d->author));
    }
    ppt_free(x);
    return k;
}
