// SPDX-License-Identifier: GPL-3.0-or-later
// Files of Slides: pptx both ways, PDF; odp.c has the ones of OpenOffice, oldppt.c those of PowerPoint 97.
#include "convert.h"
#include "odf.h"
#include "pdf.h"

#define HEAD   "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_A   "http://schemas.openxmlformats.org/drawingml/2006/main"
#define NS_R   "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define NS_PKG "http://schemas.openxmlformats.org/package/2006/relationships"
#define NSS \
    " xmlns:a=\"" NS_A "\" xmlns:r=\"" NS_R "\" xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define CT        "application/vnd.openxmlformats-officedocument."
#define URI_TABLE "http://schemas.openxmlformats.org/drawingml/2006/table"
#define URI_CHART "http://schemas.openxmlformats.org/drawingml/2006/chart"
static const double EMU = 12700;  // in a point
static const char *const SLOT[12] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5",
    "accent6", "hlink", "folHlink" };
static const char *const DASH[NDA] = { "solid", "dash", "sysDot", "dashDot" },
                         *const HEADS[NAH] = { "none", "triangle", "arrow", "oval", "diamond" },
                         *const JUMP[4][2] = { { "#next", "nextslide" }, { "#prev", "previousslide" },
                             { "#first", "firstslide" }, { "#last", "lastslide" } };

static const char *adj_name(int sh, int i) {
    return shape_adjs(sh) == 1 && sh != SH_FRAME ? "adj" : i == 0 ? "adj1" : i == 1 ? "adj2" : "adj3";
}

// ---- writing: relations, colours, fills ---------------------------------------------------------
// the relations of the part that is being written
struct part {
    struct str rel;
    int n;
};

// full: a place that the layout does not have, nothing may be left to the master
struct wr {
    struct zipw *z;
    struct deck *d;
    struct str types;
    struct pict **pic;
    int npic, nchart, id;
    struct part *p;
    const struct layout *l;
    bool full, tabbed;  // tabbed: the paragraph has tabs
};

static long emu(double pt) { return lround(clampf(pt, -160000, 160000) * EMU); }

static int w_rel(struct part *p, const char *type, const char *target, bool outside) {
    putf(&p->rel, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/%s\" Target=\"", ++p->n, type);
    xsafe(&p->rel, target, -1);
    put(&p->rel, outside ? "\" TargetMode=\"External\"/>" : "\"/>", -1);
    return p->n;
}

static void w_part(struct wr *w, const char *name, struct str *c) {
    zip_put(w->z, name, c->b ? c->b : "", c->n, true);
    c->n = 0;
}

static void w_rels(struct wr *w, const char *name, struct part *p) {
    struct str c = { 0 };
    put(&c, HEAD "<Relationships xmlns=\"" NS_PKG "\">", -1);
    if (p->rel.n) put(&c, p->rel.b, p->rel.n);
    put(&c, "</Relationships>", -1);
    w_part(w, name, &c);
    free(c.b);
    free(p->rel.b);
    *p = (struct part){ 0 };
}

static void w_col(const struct wr *w, struct str *o, color c) {
    static const char *const N[10] = { "bg1", "tx1", "bg2", "tx2", "accent1", "accent2", "accent3", "accent4",
        "accent5", "accent6" };
    int i = 0, a = c >> 24;
    while (i < 10 && ((theme_color(w->d->dz, i) ^ c) & 0xFFFFFF)) i++;
    const char *t = i < 10 ? "schemeClr" : "srgbClr";
    if (i < 10) putf(o, "<a:schemeClr val=\"%s\"", N[i]);
    else putf(o, "<a:srgbClr val=\"%06X\"", c & 0xFFFFFF);
    if (a < 255) putf(o, "><a:alpha val=\"%d\"/></a:%s>", (a * 100000 + 127) / 255, t);
    else put(o, "/>", 2);
}

static void w_solid(const struct wr *w, struct str *o, color c) {
    if (!c) {
        put(o, "<a:noFill/>", -1);
        return;
    }
    put(o, "<a:solidFill>", -1);
    w_col(w, o, c);
    put(o, "</a:solidFill>", -1);
}

static int w_pic(struct wr *w, struct pict *p) {  // the number of the relation
    int i = 0;
    while (i < w->npic && w->pic[i] != p) i++;
    char n[64];
    if (i == w->npic) {
        w->pic = realloc(w->pic, (w->npic + 1) * sizeof(*w->pic));
        w->pic[w->npic++] = p;
        snprintf(n, sizeof(n), "ppt/media/image%d.%s", i + 1, p->ext);
        zip_put(w->z, n, p->data, p->n, false);
    }
    snprintf(n, sizeof(n), "../media/image%d.%s", i + 1, p->ext);
    return w_rel(w->p, "image", n, false);
}

static void w_fill(struct wr *w, struct str *o, color a, color b, float dir) {
    if (!b) {
        w_solid(w, o, a);
        return;
    }
    put(o, "<a:gradFill rotWithShape=\"1\"><a:gsLst><a:gs pos=\"0\">", -1);
    w_col(w, o, a);
    put(o, "</a:gs><a:gs pos=\"100000\">", -1);
    w_col(w, o, b);
    putf(o, "</a:gs></a:gsLst><a:lin ang=\"%ld\" scaled=\"0\"/></a:gradFill>",
        lround(fmod(fmod(dir, 360) + 360, 360) * 60000));
}

static void w_line(struct wr *w, struct str *o, const struct obj *b) {
    if (!b->line || b->lw <= 0) {
        put(o, "<a:ln><a:noFill/></a:ln>", -1);
        return;
    }
    putf(o, "<a:ln w=\"%ld\">", emu(b->lw));
    w_solid(w, o, b->line);
    if (b->dash) putf(o, "<a:prstDash val=\"%s\"/>", DASH[b->dash % NDA]);
    if (b->head) putf(o, "<a:headEnd type=\"%s\"/>", HEADS[b->head % NAH]);
    if (b->tail) putf(o, "<a:tailEnd type=\"%s\"/>", HEADS[b->tail % NAH]);
    put(o, "</a:ln>", -1);
}

static void w_bg(struct wr *w, struct str *o, struct bground g) {
    put(o, "<p:bg><p:bgPr>", -1);
    if (g.pic) {
        putf(o, "<a:blipFill><a:blip r:embed=\"rId%d\"/>", w_pic(w, g.pic));
        float a = (float)g.pic->w / g.pic->h, b = w->d->w / w->d->h;
        int x = a > b ? (1 - b / a) * 50000 : 0, y = a > b ? 0 : (1 - a / b) * 50000;
        putf(o, "<a:srcRect l=\"%d\" t=\"%d\" r=\"%d\" b=\"%d\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", x,
            y, x, y);
    } else w_fill(w, o, g.a ? g.a : RGB(0xFFFFFF), g.b, g.dir);
    put(o, "<a:effectLst/></p:bgPr></p:bg>", -1);
}

static void w_xfrm(struct str *o, const char *tag, const struct obj *b) {
    putf(o, "<%s", tag);
    if (b->rot && b->kind != OB_LINE) putf(o, " rot=\"%ld\"", lround(fmod(fmod(b->rot, 360) + 360, 360) * 60000));
    put(o, b->mx ? " flipH=\"1\"" : "", -1);
    put(o, b->my ? " flipV=\"1\"" : "", -1);
    putf(o, "><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></%s>", emu(b->x), emu(b->y), MAX(0, emu(b->w)),
        MAX(0, emu(b->h)), tag);
}

static void w_geom(struct str *o, const struct obj *b) {
    if (b->kind == OB_LINE) {
        putf(o, "<a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>",
            b->shape == LN_ELBOW       ? "bentConnector3"
                : b->shape == LN_CURVE ? "curvedConnector3"
                : b->head || b->tail   ? "straightConnector1"
                                       : "line");
        return;
    }
    if (*b->preset) {
        put(o, "<a:prstGeom prst=\"", -1);
        xsafe(o, b->preset, -1);
        put(o, "\"><a:avLst>", -1);
        for (const char *s = b->adjs; *s;) {
            int l = strcspn(s, ";"), k = strcspn(s, "=");
            if (k < l) {
                put(o, "<a:gd name=\"", -1);
                xsafe(o, s, k);
                put(o, "\" fmla=\"val ", -1);
                xsafe(o, s + k + 1, l - k - 1);
                put(o, "\"/>", -1);
            }
            s += l;
            if (*s) s++;
        }
        put(o, "</a:avLst></a:prstGeom>", -1);
        return;
    }
    if (b->shape == SH_PATH && b->path) {
        long w = MAX(1, emu(b->w)), h = MAX(1, emu(b->h));
        putf(o,
            "<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/><a:rect l=\"0\" t=\"0\" r=\"r\" b=\"b\"/><a:pathLst><a:path w=\"%ld\" h=\"%ld\">",
            w, h);
        const float *q = b->path->xy;
        bool open = false;
        for (int i = 0; i < b->path->n; i++) {
            char k = b->path->op[i];
            if (k == 'Z') {
                if (open) put(o, "<a:close/>", -1);
                open = false;
                continue;
            }
            int n = k == 'C' ? 3 : 1;
            if (!open && k != 'M')
                putf(o, "<a:moveTo><a:pt x=\"%ld\" y=\"%ld\"/></a:moveTo>", lround(q[0] * w), lround(q[1] * h));
            open = true;
            const char *t = k == 'M' ? "moveTo" : k == 'C' ? "cubicBezTo" : "lnTo";
            putf(o, "<a:%s>", t);
            for (int j = 0; j < n; j++, q += 2)
                putf(o, "<a:pt x=\"%ld\" y=\"%ld\"/>", lround(q[0] * w), lround(q[1] * h));
            putf(o, "</a:%s>", t);
        }
        put(o, "</a:path></a:pathLst></a:custGeom>", -1);
        return;
    }
    int n = shape_adjs(b->shape);
    putf(o, "<a:prstGeom prst=\"%s\"><a:avLst>", b->shape < SH_PATH ? SHAPES[b->shape].preset : "rect");
    for (int i = 0; i < n; i++)
        putf(o, "<a:gd name=\"%s\" fmla=\"val %ld\"/>", adj_name(b->shape, i),
            lround(b->adj[i] * (shape_angle(b->shape, i) ? 60000 : 100000)));
    put(o, "</a:avLst></a:prstGeom>", -1);
}

static const char SHADOW[] =
    "<a:effectLst><a:outerShdw blurRad=\"127000\" dist=\"50800\" dir=\"5400000\" algn=\"t\" rotWithShape=\"0\"><a:srgbClr val=\"000000\"><a:alpha val=\"33000\"/></a:srgbClr></a:outerShdw></a:effectLst>";

// ---- writing: text. q is the place in the layout that the text belongs to; only what differs from it is written
static float mar_of(const struct rdoc *t, const struct pattr *a) {
    return a->left + (a->list ? t->step * (a->level + 1) : 0);
}

static color col_in(const struct rdoc *t, const struct cattr *a) {
    return a->col ? a->col : t->ink ? t->ink : RGB(0x14171F);
}

static void w_font(const struct wr *w, struct str *o, const char *n) {
    const struct design *z = w->d->dz;
    put(o, "<a:latin typeface=\"", -1);
    if (!strcasecmp(n, z->body)) put(o, "+mn-lt", -1);
    else if (!strcasecmp(n, z->head)) put(o, "+mj-lt", -1);
    else xsafe(o, n, -1);
    put(o, "\"/>", -1);
}

static int uid_at(const struct deck *d, const char *link) {
    if (*link != '#' || !isdigit((u8)link[1])) return -1;
    u32 id = strtoul(link + 1, NULL, 10);
    for (int i = 0; i < d->ns; i++)
        if (d->s[i]->uid == id) return i;
    return -1;
}

static void w_link(struct wr *w, struct str *o, const char *url) {
    if (!w->p || !*url) return;
    for (int i = 0; i < 4; i++)
        if (!strcmp(url, JUMP[i][0])) {
            putf(o, "<a:hlinkClick r:id=\"\" action=\"ppaction://hlinkshowjump?jump=%s\"/>", JUMP[i][1]);
            return;
        }
    if (*url == '#') {
        int k = uid_at(w->d, url);
        if (k < 0) return;
        char t[40];
        snprintf(t, sizeof(t), "slide%d.xml", k + 1);
        putf(o, "<a:hlinkClick r:id=\"rId%d\" action=\"ppaction://hlinksldjump\"/>", w_rel(w->p, "slide", t, false));
        return;
    }
    putf(o, "<a:hlinkClick r:id=\"rId%d\"/>", w_rel(w->p, "hyperlink", url, true));
}

static void w_rpr(struct wr *w, struct str *o, const char *tag, const struct rdoc *t, const struct cattr *a, int level,
    const struct rdoc *q) {
    const struct cattr *b = q ? &q->st[0].c : NULL;
    int fl = b ? b->fl : 0;
    putf(o, "<a:%s", tag);
    if (!q || a->size != box_size(q, level)) putf(o, " sz=\"%d\"", a->size * 50);
    if (w->full || ((a->fl ^ fl) & C_BOLD)) putf(o, " b=\"%d\"", !!(a->fl & C_BOLD));
    if ((a->fl ^ fl) & C_ITALIC) putf(o, " i=\"%d\"", !!(a->fl & C_ITALIC));
    if ((a->fl ^ fl) & C_UNDER) putf(o, " u=\"%s\"", a->fl & C_UNDER ? "sng" : "none");
    if ((a->fl ^ fl) & C_STRIKE) putf(o, " strike=\"%s\"", a->fl & C_STRIKE ? "sngStrike" : "noStrike");
    if (a->fl & (C_SUPER | C_SUB)) putf(o, " baseline=\"%d\"", a->fl & C_SUPER ? 30000 : -25000);
    struct str k = { 0 };
    color c = col_in(t, a);
    if (w->full || c != (b ? col_in(q, b) : w->d->dz->ink)) w_solid(w, &k, c);
    if (a->hi) {
        put(&k, "<a:highlight>", -1);
        w_col(w, &k, a->hi);
        put(&k, "</a:highlight>", -1);
    }
    const char *f = t->font[a->font];
    if (w->full || strcasecmp(f, b ? q->font[b->font] : w->d->dz->body)) w_font(w, &k, f);
    if (a->link && a->link <= t->nlink) w_link(w, &k, t->link[a->link - 1]);
    if (k.n) {
        putf(o, ">%s</a:%s>", k.b, tag);
    } else put(o, "/>", 2);
    free(k.b);
}

static void w_ppr(struct wr *w, struct str *o, const char *tag, const struct rdoc *t, const struct pattr *a,
    const struct rdoc *q, bool style) {
    struct pattr b = q ? q->st[0].p : (struct pattr){ .line = 1 };
    b.level = a->level;
    float m = mar_of(t, a), in = a->list ? -t->step : a->first, m0 = q ? mar_of(q, &b) : 0,
          in0 = q ? b.list ? -q->step : b.first : 0;
    bool all = style || w->full;
    struct str k = { 0 };
    putf(o, "<a:%s", tag);
    if (all || fabsf(m - m0) > 0.01f) putf(o, " marL=\"%ld\"", MAX(0, emu(m)));
    if (all || fabsf(in - in0) > 0.01f) putf(o, " indent=\"%ld\"", emu(in));
    if (!style && a->level) putf(o, " lvl=\"%d\"", a->level);
    if (w->tabbed && t->tabs > 1 && fabsf(t->tabs - 72) > 0.01f) putf(o, " defTabSz=\"%ld\"", emu(t->tabs));
    if (all || a->align != b.align)
        putf(o, " algn=\"%s\"",
            a->align == A_CENTER        ? "ctr"
                : a->align == A_RIGHT   ? "r"
                : a->align == A_JUSTIFY ? "just"
                                        : "l");
    if (all || a->line != b.line) putf(&k, "<a:lnSpc><a:spcPct val=\"%ld\"/></a:lnSpc>", lround(a->line * 100000));
    if (all || a->before != b.before) putf(&k, "<a:spcBef><a:spcPts val=\"%ld\"/></a:spcBef>", lround(a->before * 100));
    if (all || a->after != b.after) putf(&k, "<a:spcAft><a:spcPts val=\"%ld\"/></a:spcAft>", lround(a->after * 100));
    if (a->list && t->mark && (!q || t->mark != q->mark || !b.list)) {
        put(&k, "<a:buClr>", -1);
        w_col(w, &k, t->mark);
        put(&k, "</a:buClr>", -1);
    }
    if (all || a->list != b.list || a->list == LS_CHECK || a->mark != b.mark || a->start) {
        if (!a->list) put(&k, "<a:buNone/>", -1);
        else if (a->list == LS_NUMBER) {
            char ty[32];
            list_pptx(a, ty, sizeof(ty));
            putf(&k, "<a:buFont typeface=\"+mj-lt\"/><a:buAutoNum type=\"%s\"", ty);
            if (a->start) putf(&k, " startAt=\"%d\"", a->start);
            put(&k, "/>", 2);
        } else
            putf(&k, "<a:buFont typeface=\"%s\"/><a:buChar char=\"%s\"/>",
                a->list == LS_CHECK ? "Segoe UI Symbol" : "Arial", list_sign(a));
    }
    if (a->tab[0]) {
        static const char *const H[] = { "l", "ctr", "r", "dec" };
        put(&k, "<a:tabLst>", -1);
        for (int i = 0; i < RD_TABS && a->tab[i]; i++)
            putf(&k, "<a:tab pos=\"%ld\" algn=\"%s\"/>", emu(TAB_AT(a->tab[i])), H[TAB_HOW(a->tab[i])]);
        put(&k, "</a:tabLst>", -1);
    }
    if (style) {
        const struct cattr *c = &t->st[0].c;
        putf(&k, "<a:defRPr sz=\"%d\" b=\"%d\" i=\"%d\" u=\"%s\">", box_size(t, a->level) * 50, !!(c->fl & C_BOLD),
            !!(c->fl & C_ITALIC), c->fl & C_UNDER ? "sng" : "none");
        w_solid(w, &k, col_in(t, c));
        w_font(w, &k, t->font[c->font]);
        put(&k, "</a:defRPr>", -1);
    }
    if (k.n) putf(o, ">%s</a:%s>", k.b, tag);
    else put(o, "/>", 2);
    free(k.b);
}

static void w_levels(struct wr *w, struct str *o, const struct rdoc *t, int n) {
    for (int i = 0; i < n; i++) {
        char tag[24];
        snprintf(tag, sizeof(tag), "lvl%dpPr", i + 1);
        struct pattr a = t->st[0].p;
        a.level = i;
        w_ppr(w, o, tag, t, &a, NULL, true);
    }
}

static bool same_box(const struct pattr *a, const struct pattr *b) {
    return a->tbl == b->tbl && a->row == b->row && a->col == b->col;
}

static void w_para(struct wr *w, struct str *o, const struct rdoc *t, const struct para *p, const struct rdoc *q) {
    put(o, "<a:p>", -1);
    struct str k = { 0 };
    struct pattr a = p->a;
    if (a.list == LS_NUMBER) {  // every entry has the number of the first one of its list
        int i = 0, first = MAX(p->num, 1);
        while (i < t->np && t->p[i] != p) i++;
        for (int g = MIN(i, t->np) - 1; g >= 0; g--) {
            const struct para *b = t->p[g];
            if (!b->a.list || !same_box(&b->a, &a)) break;
            if (b->a.level > a.level) continue;
            if (b->a.level < a.level || b->a.list != LS_NUMBER || b->num != first - 1) break;
            first = b->num;
        }
        a.start = first > 1 ? first : 0;
    }
    w->tabbed = p->n && memchr(p->s, '\t', p->n);
    w_ppr(w, &k, "pPr", t, &a, q, false);
    w->tabbed = false;
    if (strcmp(k.b, "<a:pPr/>")) put(o, k.b, k.n);
    free(k.b);
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        int e = at + p->r[r].n, from = at;
        const struct cattr *a = &p->r[r].a;
        if (!a->pic)
            for (int i = at; i <= e; i++)
                if (i == e || p->s[i] == '\v') {
                    if (i > from) {
                        put(o, "<a:r>", -1);
                        w_rpr(w, o, "rPr", t, a, p->a.level, q);
                        put(o, "<a:t>", -1);
                        xsafe(o, p->s + from, i - from);
                        put(o, "</a:t></a:r>", -1);
                    }
                    if (i < e) {
                        put(o, "<a:br>", -1);
                        w_rpr(w, o, "rPr", t, a, p->a.level, q);
                        put(o, "</a:br>", -1);
                    }
                    from = i + 1;
                }
        at = e;
    }
    struct cattr last = p->nr ? p->r[p->nr - 1].a : t->st[0].c;
    last.link = 0;
    struct str z = { 0 };
    w_rpr(w, &z, "endParaRPr", t, &last, p->a.level, q);
    if (strcmp(z.b, "<a:endParaRPr/>")) put(o, z.b, z.n);
    free(z.b);
    put(o, "</a:p>", -1);
}

static void w_bodypr(struct str *o, const struct obj *b, const struct obj *q) {
    static const char *const V[] = { "t", "ctr", "b" };
    put(o, "<a:bodyPr", -1);
    if (!q || q->nowrap != b->nowrap) putf(o, " wrap=\"%s\"", b->nowrap ? "none" : "square");
    float a[4] = { b->ml, b->mt, b->mr, b->mb }, c[4] = { 7.2f, 3.6f, 7.2f, 3.6f };
    if (q) {
        c[0] = q->ml;
        c[1] = q->mt;
        c[2] = q->mr;
        c[3] = q->mb;
    }
    static const char *const N[] = { "lIns", "tIns", "rIns", "bIns" };
    for (int i = 0; i < 4; i++)
        if (a[i] != c[i]) putf(o, " %s=\"%ld\"", N[i], emu(a[i]));
    if (!q || q->va != b->va) putf(o, " anchor=\"%s\"", V[b->va % 3]);
    put(o, ">", 1);
    if (b->fit == FIT_SHRINK) {
        if (b->scale < 0.999f) putf(o, "<a:normAutofit fontScale=\"%ld\"/>", lround(b->scale * 100000));
        else put(o, "<a:normAutofit/>", -1);
    } else if (!q || q->fit != b->fit) put(o, b->fit == FIT_GROW ? "<a:spAutoFit/>" : "<a:noAutofit/>", -1);
    put(o, "</a:bodyPr>", -1);
}

static void w_text(struct wr *w, struct str *o, struct obj *b, const struct obj *q) {
    put(o, "<p:txBody>", -1);
    if (b->t && b->fit == FIT_SHRINK) text_place(b);
    w_bodypr(o, b, q);
    put(o, "<a:lstStyle/>", -1);
    if (b->t)
        for (int i = 0; i < b->t->np; i++) w_para(w, o, b->t, b->t->p[i], q ? q->t : NULL);
    else put(o, "<a:p/>", -1);
    put(o, "</p:txBody>", -1);
}

// ---- writing: objects ---------------------------------------------------------------------------
static void w_ph(struct str *o, int role, int idx, const char *layout) {
    static const char *const T[] = { "", "title", "subTitle", "", "pic", "sldNum", "ftr" };
    put(o, "<p:ph", -1);
    if (role == RO_TITLE && !strcmp(layout, "title")) put(o, " type=\"ctrTitle\"", -1);
    else if (*T[role]) putf(o, " type=\"%s\"", T[role]);
    if (role >= RO_NUM) put(o, " sz=\"quarter\"", -1);
    if (role != RO_TITLE) putf(o, " idx=\"%d\"", idx);
    put(o, "/>", 2);
}

static void w_name(struct wr *w, struct str *o, const struct obj *b, const char *what) {
    putf(o, "<p:cNvPr id=\"%d\" name=\"", ++w->id);
    if (*b->name) xsafe(o, b->name, -1);
    else putf(o, "%s %d", what, w->id - 1);
    put(o, "\"", 1);
    if (*b->alt) {
        put(o, " descr=\"", -1);
        xsafe(o, b->alt, -1);
        put(o, "\"", 1);
    }
    struct str k = { 0 };
    if (*b->link) w_link(w, &k, b->link);
    if (k.n) putf(o, ">%s</p:cNvPr>", k.b);
    else put(o, "/>", 2);
    free(k.b);
}

static void w_table(struct wr *w, struct str *o, struct obj *b) {
    struct rdoc *t = b->t;
    rd_layout(t);
    struct rtable *g = &t->tb[0];
    int rows = 1;
    for (int i = 0; i < t->np; i++) rows = MAX(rows, t->p[i]->a.row + 1);
    bool head = t->p[0]->a.head;
    putf(o, "<a:tbl><a:tblPr%s/><a:tblGrid>", head ? " firstRow=\"1\"" : "");
    for (int i = 0; i < g->ncol; i++) putf(o, "<a:gridCol w=\"%ld\"/>", emu(g->w[i]));
    put(o, "</a:tblGrid>", -1);
    color grid = rd_grid(t, g);
    for (int k = 0; k < t->ncell;) {
        int row = t->cell[k].row;
        putf(o, "<a:tr h=\"%ld\">", emu(t->cell[k].r.h));
        int c = 0;
        for (; k < t->ncell && t->cell[k].row == row; k++) {
            struct rcell *q = &t->cell[k];
            if (q->col < c) continue;
            for (; c < q->col && c < g->ncol; c++)
                put(o, "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p/></a:txBody><a:tcPr/></a:tc>", -1);
            int span = CLAMP(q->span, 1, g->ncol - c), down = 1;
            for (int m = k + 1; m < t->ncell && !q->vjoin; m++)
                if (t->cell[m].col == q->col) {
                    if (!t->cell[m].vjoin || t->cell[m].row != row + down) break;
                    down++;
                }
            put(o, "<a:tc", -1);
            if (span > 1) putf(o, " gridSpan=\"%d\"", span);
            if (down > 1) putf(o, " rowSpan=\"%d\"", down);
            if (q->vjoin) put(o, " vMerge=\"1\"", -1);
            put(o, "><a:txBody><a:bodyPr/><a:lstStyle/>", -1);
            for (int p = q->p0; p < q->p1; p++) {
                struct para e = *t->p[p];
                e.a.before = 0;
                e.a.shade = 0;
                w_para(w, o, t, &e, NULL);
            }
            putf(o, "</a:txBody><a:tcPr marL=\"%ld\" marR=\"%ld\" marT=\"%ld\" marB=\"%ld\"%s>", emu(g->side),
                emu(g->side), emu(g->pad), emu(g->pad),
                t->p[q->p0]->a.va == VC_BOTTOM                  ? " anchor=\"b\""
                    : t->p[q->p0]->a.va == VC_MIDDLE || !g->top ? " anchor=\"ctr\""
                                                                : "");
            for (int e = 0; e < 4; e++) {
                static const char *const E[] = { "lnL", "lnR", "lnT", "lnB" };
                putf(o, "<a:%s w=\"9525\">", E[e]);
                w_solid(w, o, g->lines ? grid : 0);
                putf(o, "</a:%s>", E[e]);
            }
            w_solid(w, o, q->shade);
            put(o, "</a:tcPr></a:tc>", -1);
            for (int m = 1; m < span; m++)
                putf(o, "<a:tc hMerge=\"1\"%s><a:txBody><a:bodyPr/><a:lstStyle/><a:p/></a:txBody><a:tcPr/></a:tc>",
                    q->vjoin ? " vMerge=\"1\"" : "");
            c += span;
        }
        for (; c < g->ncol; c++)
            put(o, "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p/></a:txBody><a:tcPr/></a:tc>", -1);
        put(o, "</a:tr>", -1);
    }
    put(o, "</a:tbl>", -1);
}

static int w_chart(struct wr *w, struct slide *s, struct obj *b) {
    int k = ++w->nchart;
    char n[80];
    size_t len;
    char *x = book_bytes(b->bk, &len);
    snprintf(n, sizeof(n), "ppt/embeddings/sheet%d.xlsx", k);
    zip_put(w->z, n, x, len, false);
    free(x);
    struct part p = { 0 };
    snprintf(n, sizeof(n), "../embeddings/sheet%d.xlsx", k);
    w_rel(&p, "package", n, false);
    snprintf(n, sizeof(n), "ppt/charts/_rels/chart%d.xml.rels", k);
    w_rels(w, n, &p);
    struct str c = { 0 };
    chart_xml(&c, b->bk, b->ch, b->ch->ink ? b->ch->ink : ink_of(w->d, s),
        "<c:externalData r:id=\"rId1\"><c:autoUpdate val=\"0\"/></c:externalData>");
    snprintf(n, sizeof(n), "ppt/charts/chart%d.xml", k);
    w_part(w, n, &c);
    free(c.b);
    putf(&w->types, "<Override PartName=\"/ppt/charts/chart%d.xml\" ContentType=\"" CT "drawingml.chart+xml\"/>", k);
    snprintf(n, sizeof(n), "../charts/chart%d.xml", k);
    return w_rel(w->p, "chart", n, false);
}

static const struct obj *place_of(const struct layout *l, const struct obj *b) {
    for (int i = 0; b->role && i < l->n; i++)
        if (l->o[i]->role == b->role && l->o[i]->idx == b->idx) return l->o[i];
    return NULL;
}

static void w_obj(struct wr *w, struct str *o, struct slide *s, struct obj *b, bool group) {
    const struct obj *q = group || !w->l ? NULL : place_of(w->l, b);
    const char *lt = w->l ? w->l->type : "";
#define PLACE()                                                     \
    do {                                                            \
        put(o, "<p:nvPr>", -1);                                     \
        if (q || (b->role && !group)) w_ph(o, b->role, b->idx, lt); \
        put(o, "</p:nvPr>", -1);                                    \
    } while (0)
    if (b->kind == OB_TABLE || (b->kind == OB_CHART && b->ch)) {
        put(o, "<p:graphicFrame><p:nvGraphicFramePr>", -1);
        w_name(w, o, b, b->kind == OB_TABLE ? "Table" : "Chart");
        put(o, "<p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr>", -1);
        PLACE();
        put(o, "</p:nvGraphicFramePr>", -1);
        struct obj f = *b;
        f.rot = 0;
        f.mx = f.my = false;
        w_xfrm(o, "p:xfrm", &f);
        if (b->kind == OB_TABLE) {
            put(o, "<a:graphic><a:graphicData uri=\"" URI_TABLE "\">", -1);
            w_table(w, o, b);
        } else
            putf(o,
                "<a:graphic><a:graphicData uri=\"" URI_CHART "\"><c:chart xmlns:c=\"" URI_CHART "\" r:id=\"rId%d\"/>",
                w_chart(w, s, b));
        put(o, "</a:graphicData></a:graphic></p:graphicFrame>", -1);
        return;
    }
    if (b->kind == OB_LINE) {
        put(o, "<p:cxnSp><p:nvCxnSpPr>", -1);
        w_name(w, o, b, "Line");
        put(o, "<p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr>", -1);
        w_xfrm(o, "a:xfrm", b);
        w_geom(o, b);
        w_line(w, o, b);
        if (b->shadow) put(o, SHADOW, -1);
        put(o, "</p:spPr></p:cxnSp>", -1);
        return;
    }
    if (b->pic) {
        put(o, "<p:pic><p:nvPicPr>", -1);
        w_name(w, o, b, "Picture");
        put(o, "<p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr>", -1);
        PLACE();
        putf(o, "</p:nvPicPr><p:blipFill><a:blip r:embed=\"rId%d\"", w_pic(w, b->pic));
        if (b->op < 0.999f) putf(o, "><a:alphaModFix amt=\"%ld\"/></a:blip>", lround(b->op * 100000));
        else put(o, "/>", 2);
        bool crop = false;
        for (int i = 0; i < 4; i++) crop |= b->crop[i] > 0.0005f;
        if (crop)
            putf(o, "<a:srcRect l=\"%ld\" t=\"%ld\" r=\"%ld\" b=\"%ld\"/>", lround(b->crop[0] * 100000),
                lround(b->crop[1] * 100000), lround(b->crop[2] * 100000), lround(b->crop[3] * 100000));
        put(o, "<a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>", -1);
        struct obj f = *b;
        f.kind = OB_BOX;
        *f.preset = 0;
        if (f.shape != SH_ROUND && f.shape != SH_ELLIPSE) f.shape = SH_RECT;
        w_xfrm(o, "a:xfrm", &f);
        w_geom(o, &f);
        if (b->line && b->lw > 0) w_line(w, o, b);
        if (b->shadow) put(o, SHADOW, -1);
        put(o, "</p:spPr></p:pic>", -1);
        return;
    }
    put(o, "<p:sp><p:nvSpPr>", -1);
    bool place = b->role && !group, text = b->shape == SH_RECT && !b->fill && !b->line && !place;
    w_name(w, o, b, b->role == RO_TITLE ? "Title" : b->role ? "Text" : text ? "Text" : SHAPES[b->shape % NSHAPE].name);
    put(o,
        place      ? "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr>"
            : text ? "<p:cNvSpPr txBox=\"1\"/>"
                   : "<p:cNvSpPr/>",
        -1);
    PLACE();
    put(o, "</p:nvSpPr><p:spPr>", -1);
    if (!q || b->own || b->rot || b->mx || b->my || b->x != q->x || b->y != q->y || b->w != q->w || b->h != q->h)
        w_xfrm(o, "a:xfrm", b);
    if (!q || b->shape != q->shape || memcmp(b->adj, q->adj, sizeof(b->adj))) w_geom(o, b);
    if (q ? b->fill != q->fill || b->fill2 != q->fill2 || b->gdir != q->gdir : true)
        w_fill(w, o, b->fill, b->fill2, b->gdir);
    if (q ? b->line != q->line || b->lw != q->lw || b->dash != q->dash : b->line && b->lw > 0) w_line(w, o, b);
    if (b->shadow) put(o, SHADOW, -1);
    put(o, "</p:spPr>", -1);
    w->full = place && !q;
    if (b->t) rd_number(b->t);
    if (b->t || q) w_text(w, o, b, q);
    w->full = false;
    put(o, "</p:sp>", -1);
#undef PLACE
}

#define TREE \
    "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"

// a place of a layout, with everything that the texts in it inherit
static void w_place(struct wr *w, struct str *o, struct obj *b, const char *layout, bool master) {
    static const char *const N[] = { "", "Title", "Subtitle", "Text", "Picture", "Number", "Footer" };
    put(o, "<p:sp><p:nvSpPr>", -1);
    w_name(w, o, b, N[b->role]);
    put(o, "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr>", -1);
    if (master && b->role == RO_BODY) put(o, "<p:ph type=\"body\" idx=\"1\"/>", -1);
    else w_ph(o, b->role, b->idx, layout);
    put(o, "</p:nvPr></p:nvSpPr><p:spPr>", -1);
    w_xfrm(o, "a:xfrm", b);
    if (b->shape || master) w_geom(o, b);
    if (b->fill) w_fill(w, o, b->fill, b->fill2, b->gdir);
    if (b->line && b->lw > 0) w_line(w, o, b);
    put(o, "</p:spPr><p:txBody>", -1);
    struct obj plain = *b;
    plain.scale = 1;
    w_bodypr(o, &plain, NULL);
    put(o, "<a:lstStyle>", -1);
    w_levels(w, o, b->t, b->role < RO_NUM ? 9 : 1);
    put(o, "</a:lstStyle><a:p>", -1);
    if (b->role == RO_NUM)
        put(o, "<a:fld id=\"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}\" type=\"slidenum\"><a:rPr/><a:t>‹#›</a:t></a:fld>",
            -1);
    else if (b->role != RO_FOOT) putf(o, "<a:r><a:rPr/><a:t>%s</a:t></a:r>", N[b->role]);
    put(o, "</a:p></p:txBody></p:sp>", -1);
}

static void w_objects(struct wr *w, struct str *o, struct slide *s) {
    for (int i = 0; i < s->n;) {
        struct obj *b = s->o[i];
        int e = i + 1;
        while (b->grp && e < s->n && s->o[e]->grp == b->grp) e++;
        if (!b->grp || e == i + 1) {
            w_obj(w, o, s, b, false);
            i++;
            continue;
        }
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int k = i; k < e; k++) {
            x0 = MIN(x0, s->o[k]->x);
            y0 = MIN(y0, s->o[k]->y);
            x1 = MAX(x1, s->o[k]->x + s->o[k]->w);
            y1 = MAX(y1, s->o[k]->y + s->o[k]->h);
        }
        long a[4] = { emu(x0), emu(y0), emu(x1 - x0), emu(y1 - y0) };
        putf(o,
            "<p:grpSp><p:nvGrpSpPr><p:cNvPr id=\"%d\" name=\"Group\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"%ld\" y=\"%ld\"/><a:ext cx=\"%ld\" cy=\"%ld\"/><a:chOff x=\"%ld\" y=\"%ld\"/><a:chExt cx=\"%ld\" cy=\"%ld\"/></a:xfrm></p:grpSpPr>",
            ++w->id, a[0], a[1], a[2], a[3], a[0], a[1], a[2], a[3]);
        for (; i < e; i++) w_obj(w, o, s, s->o[i], true);
        put(o, "</p:grpSp>", -1);
    }
}

// ---- writing: the parts -------------------------------------------------------------------------
static void w_theme(struct wr *w, const char *name) {
    const struct design *z = w->d->dz;
    struct str c = { 0 };
    put(&c, HEAD "<a:theme xmlns:a=\"" NS_A "\" name=\"", -1);
    xsafe(&c, z->name, -1);
    put(&c, "\"><a:themeElements><a:clrScheme name=\"", -1);
    xsafe(&c, z->name, -1);
    put(&c, "\">", -1);
    bool dk = z->dark;
    color q[12] = { dk ? z->bg : z->ink, dk ? z->ink : z->bg, dk ? z->bg2 : z->ink2, dk ? z->ink2 : z->bg2, z->ac[0],
        z->ac[1], z->ac[2], z->ac[3], z->ac[4], z->ac[5], z->link, mix(z->link, z->ink2, 0.5f) };
    for (int i = 0; i < 12; i++) putf(&c, "<a:%s><a:srgbClr val=\"%06X\"/></a:%s>", SLOT[i], q[i] & 0xFFFFFF, SLOT[i]);
    put(&c, "</a:clrScheme><a:fontScheme name=\"", -1);
    xsafe(&c, z->name, -1);
    put(&c, "\"><a:majorFont><a:latin typeface=\"", -1);
    xsafe(&c, z->head, -1);
    put(&c, "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:majorFont><a:minorFont><a:latin typeface=\"", -1);
    xsafe(&c, z->body, -1);
    put(&c,
        "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme><a:fmtScheme name=\"Plain\"><a:fillStyleLst>",
        -1);
    for (int i = 0; i < 3; i++) put(&c, "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>", -1);
    put(&c, "</a:fillStyleLst><a:lnStyleLst>", -1);
    for (int i = 0; i < 3; i++)
        putf(&c,
            "<a:ln w=\"%d\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:prstDash val=\"solid\"/></a:ln>",
            6350 * (i + 1));
    put(&c, "</a:lnStyleLst><a:effectStyleLst>", -1);
    for (int i = 0; i < 3; i++) put(&c, "<a:effectStyle><a:effectLst/></a:effectStyle>", -1);
    put(&c, "</a:effectStyleLst><a:bgFillStyleLst>", -1);
    for (int i = 0; i < 3; i++) put(&c, "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>", -1);
    put(&c, "</a:bgFillStyleLst></a:fmtScheme></a:themeElements><a:objectDefaults/><a:extraClrSchemeLst/></a:theme>",
        -1);
    w_part(w, name, &c);
    free(c.b);
}

static void w_map(struct wr *w, struct str *o) {
    bool dk = w->d->dz->dark;
    putf(o,
        "<p:clrMap bg1=\"%s\" tx1=\"%s\" bg2=\"%s\" tx2=\"%s\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>",
        dk ? "dk1" : "lt1", dk ? "lt1" : "dk1", dk ? "dk2" : "lt2", dk ? "lt2" : "dk2");
}

static void w_layouts(struct wr *w) {
    struct design *z = w->d->dz;
    struct str c = { 0 };
    struct part p = { 0 };
    w->p = &p;
    char n[80];
    const struct layout *m = NULL;
    struct obj *role[7] = { 0 };
    for (int k = 0; k < z->nl; k++) {
        struct layout *l = &z->l[k];
        bool good = !strcmp(l->type, "obj");
        if (good) m = l;
        for (int i = 0; i < l->n; i++) {
            struct obj *b = l->o[i];
            if (b->role && b->t && (!role[b->role] || good)) role[b->role] = b;
        }
    }
    struct design *own = NULL;
    if (!role[RO_TITLE] || !role[RO_BODY]) {
        own = design_new(0, w->d->w, w->d->h);
        for (int i = 0; i < own->l[1].n; i++) {
            struct obj *b = own->l[1].o[i];
            if (b->role && !role[b->role]) role[b->role] = b;
        }
    }
    (void)m;
    put(&c, HEAD "<p:sldMaster" NSS "><p:cSld>", -1);
    w->id = 1;
    w_bg(w, &c, (struct bground){ z->bg });
    put(&c, "<p:spTree>" TREE, -1);
    static const int R[] = { RO_TITLE, RO_BODY, RO_FOOT, RO_NUM };
    for (int i = 0; i < 4; i++)
        if (role[R[i]]) w_place(w, &c, role[R[i]], "", true);
    put(&c, "</p:spTree></p:cSld>", -1);
    w_map(w, &c);
    put(&c, "<p:sldLayoutIdLst>", -1);
    for (int i = 0; i < z->nl; i++) {
        snprintf(n, sizeof(n), "../slideLayouts/slideLayout%d.xml", i + 1);
        putf(&c, "<p:sldLayoutId id=\"%u\" r:id=\"rId%d\"/>", 2147483649u + i, w_rel(&p, "slideLayout", n, false));
    }
    put(&c, "</p:sldLayoutIdLst><p:txStyles><p:titleStyle>", -1);
    w_levels(w, &c, role[RO_TITLE]->t, 9);
    put(&c, "</p:titleStyle><p:bodyStyle>", -1);
    w_levels(w, &c, role[RO_BODY]->t, 9);
    put(&c,
        "</p:bodyStyle><p:otherStyle><a:lvl1pPr marL=\"0\" algn=\"l\"><a:defRPr sz=\"1800\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill><a:latin typeface=\"+mn-lt\"/></a:defRPr></a:lvl1pPr></p:otherStyle></p:txStyles></p:sldMaster>",
        -1);
    w_part(w, "ppt/slideMasters/slideMaster1.xml", &c);
    w_rel(&p, "theme", "../theme/theme1.xml", false);
    w_rels(w, "ppt/slideMasters/_rels/slideMaster1.xml.rels", &p);
    put(&w->types,
        "<Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" ContentType=\"" CT
        "presentationml.slideMaster+xml\"/>",
        -1);
    design_free(own);
    for (int k = 0; k < z->nl; k++) {
        struct layout *l = &z->l[k];
        w->id = 1;
        put(&c, HEAD "<p:sldLayout" NSS " type=\"", -1);
        xsafe(&c, *l->type ? l->type : "cust", -1);
        put(&c, "\" preserve=\"1\"><p:cSld name=\"", -1);
        xsafe(&c, l->name, -1);
        put(&c, "\">", -1);
        w_bg(w, &c, l->bg);
        put(&c, "<p:spTree>" TREE, -1);
        struct slide fake = { .lay = k };
        w->l = NULL;
        for (int i = 0; i < l->n; i++)
            if (!l->o[i]->role) w_obj(w, &c, &fake, l->o[i], false);
        for (int i = 0; i < l->n; i++)
            if (l->o[i]->role && l->o[i]->t) w_place(w, &c, l->o[i], l->type, false);
        put(&c, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>", -1);
        snprintf(n, sizeof(n), "ppt/slideLayouts/slideLayout%d.xml", k + 1);
        w_part(w, n, &c);
        w_rel(&p, "slideMaster", "../slideMasters/slideMaster1.xml", false);
        snprintf(n, sizeof(n), "ppt/slideLayouts/_rels/slideLayout%d.xml.rels", k + 1);
        w_rels(w, n, &p);
        putf(&w->types,
            "<Override PartName=\"/ppt/slideLayouts/slideLayout%d.xml\" ContentType=\"" CT
            "presentationml.slideLayout+xml\"/>",
            k + 1);
    }
    free(c.b);
}

static void w_trans(struct str *o, const struct slide *s) {
    static const char *const T[NTR] = { "", "<p:fade/>", "<p:push dir=\"l\"/>", "<p:wipe dir=\"l\"/>",
        "<p:zoom dir=\"in\"/>" };
    if (!s->trans && s->stay <= 0) return;
    char adv[40] = "";
    if (s->stay > 0) snprintf(adv, sizeof(adv), " advTm=\"%ld\"", lround(s->stay * 1000));
    const char *spd = s->tsec > 0.8f ? "slow" : s->tsec > 0.35f ? "med" : "fast", *t = T[s->trans % NTR];
    putf(o,
        "<mc:AlternateContent xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\"><mc:Choice xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" Requires=\"p14\"><p:transition spd=\"%s\" p14:dur=\"%ld\"%s>%s</p:transition></mc:Choice><mc:Fallback><p:transition spd=\"%s\"%s>%s</p:transition></mc:Fallback></mc:AlternateContent>",
        spd, lround(s->tsec * 1000), adv, t, spd, adv, t);
}

static void w_field(struct wr *w, struct str *o, const struct obj *q, const char *text) {  // the number or the footer
    putf(o, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"%s\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr>",
        w->id + 1, q->role == RO_NUM ? "Slide number" : "Footer");
    w->id++;
    w_ph(o, q->role, q->idx, "");
    put(o, "</p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/><a:p>", -1);
    if (q->role == RO_NUM)
        putf(o, "<a:fld id=\"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}\" type=\"slidenum\"><a:rPr/><a:t>%s</a:t></a:fld>",
            text);
    else {
        put(o, "<a:r><a:rPr/><a:t>", -1);
        xsafe(o, text, -1);
        put(o, "</a:t></a:r>", -1);
    }
    put(o, "</a:p></p:txBody></p:sp>", -1);
}

static bool has_notes(const struct slide *s) { return s->notes && (s->notes->np > 1 || s->notes->p[0]->n); }

static void w_slide(struct wr *w, int k) {
    struct deck *d = w->d;
    struct slide *s = d->s[k];
    struct str c = { 0 };
    struct part p = { 0 };
    w->p = &p;
    const struct layout *l = w->l = lay_of(d, s);
    char n[80];
    snprintf(n, sizeof(n), "../slideLayouts/slideLayout%d.xml", (int)(l - d->dz->l) + 1);
    w_rel(&p, "slideLayout", n, false);
    w->id = 1;
    putf(&c, HEAD "<p:sld" NSS "%s><p:cSld>", s->hidden ? " show=\"0\"" : "");
    if (s->own_bg) w_bg(w, &c, s->bg);
    put(&c, "<p:spTree>" TREE, -1);
    w_objects(w, &c, s);
    if (strcmp(l->type, "title")) {
        char num[16];
        snprintf(num, sizeof(num), "%d", k + 1);
        for (int i = 0; i < l->n; i++)
            if ((l->o[i]->role == RO_NUM && d->numbers) || (l->o[i]->role == RO_FOOT && *d->foot))
                w_field(w, &c, l->o[i], l->o[i]->role == RO_NUM ? num : d->foot);
    }
    put(&c, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>", -1);
    w_trans(&c, s);
    put(&c, "</p:sld>", -1);
    snprintf(n, sizeof(n), "ppt/slides/slide%d.xml", k + 1);
    w_part(w, n, &c);
    putf(&w->types, "<Override PartName=\"/%s\" ContentType=\"" CT "presentationml.slide+xml\"/>", n);
    if (has_notes(s)) {
        snprintf(n, sizeof(n), "../notesSlides/notesSlide%d.xml", k + 1);
        w_rel(&p, "notesSlide", n, false);
    }
    snprintf(n, sizeof(n), "ppt/slides/_rels/slide%d.xml.rels", k + 1);
    w_rels(w, n, &p);
    if (!has_notes(s)) {
        free(c.b);
        return;
    }
    put(&c,
        HEAD
        "<p:notes" NSS "><p:cSld><p:spTree>" TREE
        "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\"/></p:nvPr></p:nvSpPr><p:spPr/></p:sp><p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/>",
        -1);
    struct rdoc *q = notes_new();
    q->ink = s->notes->ink;
    for (int i = 0; i < s->notes->np; i++) w_para(w, &c, s->notes, s->notes->p[i], q);
    rd_free(q);
    put(&c, "</p:txBody></p:sp></p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:notes>", -1);
    snprintf(n, sizeof(n), "ppt/notesSlides/notesSlide%d.xml", k + 1);
    w_part(w, n, &c);
    putf(&w->types, "<Override PartName=\"/%s\" ContentType=\"" CT "presentationml.notesSlide+xml\"/>", n);
    w_rel(&p, "notesMaster", "../notesMasters/notesMaster1.xml", false);
    snprintf(n, sizeof(n), "../slides/slide%d.xml", k + 1);
    w_rel(&p, "slide", n, false);
    snprintf(n, sizeof(n), "ppt/notesSlides/_rels/notesSlide%d.xml.rels", k + 1);
    w_rels(w, n, &p);
    free(c.b);
}

int deck_save(struct deck *d, const char *path, char *err, int en) {
    if (ext_in(path, "odp")) {
        int r = odp_save(d, path);
        if (r) snprintf(err, en, "%s", strerror(errno));
        return r;
    }
    if (ext_in(path, "pdf")) {
        int r = deck_pdf(d, path);
        if (r) snprintf(err, en, "%s", strerror(errno));
        return r;
    }
    struct wr w = { .z = zip_new(), .d = d };
    struct str c = { 0 }, t = { 0 };
    struct part p = { 0 };
    bool notes = false;
    for (int i = 0; i < d->ns; i++) notes |= has_notes(d->s[i]);
    w_theme(&w, "ppt/theme/theme1.xml");
    w_layouts(&w);
    for (int i = 0; i < d->ns; i++) w_slide(&w, i);
    w_rel(&p, "slideMaster", "slideMasters/slideMaster1.xml", false);
    for (int i = 0; i < d->ns; i++) {
        char n[60];
        snprintf(n, sizeof(n), "slides/slide%d.xml", i + 1);
        w_rel(&p, "slide", n, false);
    }
    put(&c,
        HEAD
        "<p:presentation" NSS
        " saveSubsetFonts=\"1\"><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst>",
        -1);
    if (notes)
        putf(&c, "<p:notesMasterIdLst><p:notesMasterId r:id=\"rId%d\"/></p:notesMasterIdLst>",
            w_rel(&p, "notesMaster", "notesMasters/notesMaster1.xml", false));
    put(&c, "<p:sldIdLst>", -1);
    for (int i = 0; i < d->ns; i++) putf(&c, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + i, i + 2);
    putf(&c,
        "</p:sldIdLst><p:sldSz cx=\"%ld\" cy=\"%ld\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/><p:defaultTextStyle><a:lvl1pPr marL=\"0\" algn=\"l\"><a:defRPr sz=\"1800\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill><a:latin typeface=\"+mn-lt\"/></a:defRPr></a:lvl1pPr></p:defaultTextStyle></p:presentation>",
        emu(d->w), emu(d->h));
    w_part(&w, "ppt/presentation.xml", &c);
    w_rel(&p, "theme", "theme/theme1.xml", false);
    w_rel(&p, "presProps", "presProps.xml", false);
    w_rel(&p, "viewProps", "viewProps.xml", false);
    w_rel(&p, "tableStyles", "tableStyles.xml", false);
    w_rels(&w, "ppt/_rels/presentation.xml.rels", &p);
    put(&c, HEAD "<p:presentationPr" NSS "/>", -1);
    w_part(&w, "ppt/presProps.xml", &c);
    put(&c, HEAD "<p:viewPr" NSS "/>", -1);
    w_part(&w, "ppt/viewProps.xml", &c);
    put(&c, HEAD "<a:tblStyleLst xmlns:a=\"" NS_A "\" def=\"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}\"/>", -1);
    w_part(&w, "ppt/tableStyles.xml", &c);
    if (notes) {
        w_theme(&w, "ppt/theme/theme2.xml");
        put(&c,
            HEAD
            "<p:notesMaster" NSS
            "><p:cSld><p:bg><p:bgPr><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg><p:spTree>" TREE
            "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\" idx=\"2\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"685800\"/><a:ext cx=\"5486400\" cy=\"3086100\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/><a:ln w=\"9525\"><a:solidFill><a:srgbClr val=\"808080\"/></a:solidFill></a:ln></p:spPr></p:sp><p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" sz=\"quarter\" idx=\"3\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"4114800\"/><a:ext cx=\"5486400\" cy=\"4343400\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr/><a:t>Notes</a:t></a:r></a:p></p:txBody></p:sp></p:spTree></p:cSld>",
            -1);
        w_map(&w, &c);
        put(&c,
            "<p:notesStyle><a:lvl1pPr marL=\"0\" algn=\"l\"><a:defRPr sz=\"1200\"><a:solidFill><a:srgbClr val=\"14171F\"/></a:solidFill><a:latin typeface=\"+mn-lt\"/></a:defRPr></a:lvl1pPr></p:notesStyle></p:notesMaster>",
            -1);
        w_part(&w, "ppt/notesMasters/notesMaster1.xml", &c);
        w_rel(&p, "theme", "../theme/theme2.xml", false);
        w_rels(&w, "ppt/notesMasters/_rels/notesMaster1.xml.rels", &p);
        put(&w.types,
            "<Override PartName=\"/ppt/notesMasters/notesMaster1.xml\" ContentType=\"" CT
            "presentationml.notesMaster+xml\"/><Override PartName=\"/ppt/theme/theme2.xml\" ContentType=\"" CT
            "theme+xml\"/>",
            -1);
    }
    time_t now = time(NULL);
    struct tm m;
    gmtime_r(&now, &m);
    put(&c,
        HEAD
        "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>",
        -1);
    xsafe(&c, d->title, -1);
    put(&c, "</dc:title><dc:creator>", -1);
    xsafe(&c, d->author, -1);
    putf(&c,
        "</dc:creator><dcterms:modified xsi:type=\"dcterms:W3CDTF\">%04d-%02d-%02dT%02d:%02d:%02dZ</dcterms:modified></cp:coreProperties>",
        m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
    w_part(&w, "docProps/core.xml", &c);
    putf(&c,
        HEAD
        "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>Slides</Application><Slides>%d</Slides></Properties>",
        d->ns);
    w_part(&w, "docProps/app.xml", &c);
    put(&c,
        HEAD
        "<Relationships xmlns=\"" NS_PKG "\"><Relationship Id=\"rId1\" Type=\"" NS_R
        "/officeDocument\" Target=\"ppt/presentation.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/><Relationship Id=\"rId3\" Type=\"" NS_R
        "/extended-properties\" Target=\"docProps/app.xml\"/></Relationships>",
        -1);
    w_part(&w, "_rels/.rels", &c);
    put(&t,
        HEAD
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"xlsx\" ContentType=\"" CT
        "spreadsheetml.sheet\"/>",
        -1);
    for (int i = 0; i < w.npic; i++) {
        bool seen = false;
        for (int k = 0; k < i; k++) seen |= !strcmp(w.pic[k]->ext, w.pic[i]->ext);
        if (!seen) {
            const char *x = w.pic[i]->ext;
            putf(&t, "<Default Extension=\"%s\" ContentType=\"image/%s\"/>", x, !strcmp(x, "jpg") ? "jpeg" : x);
        }
    }
    put(&t,
        "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"" CT
        "presentationml.presentation.main+xml\"/><Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"" CT
        "theme+xml\"/><Override PartName=\"/ppt/presProps.xml\" ContentType=\"" CT
        "presentationml.presProps+xml\"/><Override PartName=\"/ppt/viewProps.xml\" ContentType=\"" CT
        "presentationml.viewProps+xml\"/><Override PartName=\"/ppt/tableStyles.xml\" ContentType=\"" CT
        "presentationml.tableStyles+xml\"/><Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/><Override PartName=\"/docProps/app.xml\" ContentType=\"" CT
        "extended-properties+xml\"/>",
        -1);
    put(&t, w.types.b, w.types.n);
    put(&t, "</Types>", -1);
    w_part(&w, "[Content_Types].xml", &t);
    free(c.b);
    free(t.b);
    free(w.types.b);
    free(w.pic);
    int r = zip_write(w.z, path);
    if (r) snprintf(err, en, "%s", strerror(errno));
    return r;
}

// ---- PDF ----------------------------------------------------------------------------------------
int deck_pdf(struct deck *d, const char *path) {
    struct pdf *f = pdf_new(*d->title ? d->title : base_name(path));
    pdf_to(f, path);
    int page[d->ns], np = 0;
    for (int i = 0; i < d->ns; i++) page[i] = d->s[i]->hidden ? -1 : np++;
    for (int i = 0; i < d->ns; i++) {
        if (page[i] < 0) continue;
        struct slide *s = d->s[i];
        struct canvas *c = pdf_page(f, d->w, d->h);
        char t[120];
        slide_title(d, i, t, sizeof(t));
        pdf_mark(f, 0, t, 0);
        slide_draw(c, d, s, 0, 0, 1, 0, NULL);
        for (int k = 0; k < s->n; k++) {
            struct obj *o = s->o[k];
            if (*o->link) {
                int to = uid_at(d, o->link);
                struct rect r = R(o->x, o->y, o->w, o->h);
                if (to >= 0 && page[to] >= 0) pdf_goto(f, r, page[to], 0);
                else if (*o->link != '#') pdf_link(f, r, o->link);
            }
            if (!o->t || o->rot || (o->kind != OB_BOX && o->kind != OB_TABLE)) continue;
            struct tplace p = text_place(o);
            struct rect r;
            const char *u;
            for (int at = 0; (at = rd_link_box(o->t, at, &r, &u));) {
                r = R(o->x + p.x + r.x * p.z, o->y + p.y + r.y * p.z, r.w * p.z, r.h * p.z);
                int to = uid_at(d, u);
                if (to >= 0 && page[to] >= 0) pdf_goto(f, r, page[to], 0);
                else if (*u != '#') pdf_link(f, r, u);
            }
        }
    }
    if (!np) pdf_page(f, d->w, d->h);
    return pdf_save(f, path);
}

// ---- reading: colours, fills, lines -------------------------------------------------------------
// what a paragraph and its letters look like; pb, pa, lp: before, after and line are percent, percent and points
struct lv {
    float size, ml, in, before, after, line;
    color col, hi, mark;
    u8 fl, al, list, caps, checked, level, sign;  // sign: pattr.mark
    u16 start, tab[RD_TABS];
    bool pb, pa, lp;
    char font[48];
    float tabs;  // from one tab to the next
};

struct thm {
    color c[12];
    char head[48], body[48];
    struct xml *x;
    struct xn *fmt;
};

struct master {
    char part[200];
    struct xml *x, *rels;
    struct thm t;
    u8 map[12];
};

// plain: without the shapes of the master
struct lay {
    int m;
    char part[200];
    struct xml *x, *rels;
    bool plain;
};

struct rd {
    struct zipf *z;
    struct deck *d;
    struct master m[24];
    int nm;
    struct lay *l;
    int nl;
    const struct thm *t;
    const u8 *map;
    color ph, gfill;
    const struct xml *rels;
    char dir[200];
    struct lv def[9];
    struct {
        char name[200];
        struct pict *p;
    } *pic;
    int npic, depth;
    char (*parts)[200];
    u32 uid0;
    int ns;
    struct xml *tstyles;
    const struct xn *pres;
    long left;
};

static const struct lv PLAIN = { .size = 18, .line = 1 };
static float pt(double e) { return clampf(e / EMU, -20000, 20000); }

static double frac(const struct xn *n, const char *a, double other) {
    const char *v = xa(n, a);
    if (!v) return other;
    char *e;
    double d = strtod(v, &e);
    return e == v || !isfinite(d) ? other : *e == '%' ? d / 100 : d / 100000;
}

static bool yes(const char *v) { return v && (*v == '1' || *v == 't' || !strcmp(v, "on")); }

static struct xn *nth(const struct xn *n, int i) {
    struct xn *k = n && i >= 0 ? n->kid : NULL;
    for (; k; k = k->next)
        if (k->name && !i--) return k;
    return NULL;
}

static float hue(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    return t < 1 / 6.0f ? p + (q - p) * 6 * t : t < 0.5f ? q : t < 2 / 3.0f ? p + (q - p) * (2 / 3.0f - t) * 6 : p;
}

static void to_hsl(const float *c, float *o) {
    float a = MAX(c[0], MAX(c[1], c[2])), b = MIN(c[0], MIN(c[1], c[2])), l = (a + b) / 2, d = a - b;
    o[0] = o[1] = 0;
    o[2] = l;
    if (d < 1e-6f) return;
    o[1] = l > 0.5f ? d / (2 - a - b) : d / (a + b);
    o[0] = a == c[0] ? (c[1] - c[2]) / d + (c[1] < c[2] ? 6 : 0)
        : a == c[1]  ? (c[2] - c[0]) / d + 2
                     : (c[0] - c[1]) / d + 4;
    o[0] /= 6;
}

static void from_hsl(const float *h, float *o) {
    float l = clampf(h[2], 0, 1), s = clampf(h[1], 0, 1), q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q,
          t = h[0] - floorf(h[0]);
    o[0] = hue(p, q, t + 1 / 3.0f);
    o[1] = hue(p, q, t);
    o[2] = hue(p, q, t - 1 / 3.0f);
}

static color named(const char *v) {
    char b[40];
    int n = 0;
    const char *s = v;
    static const char *const S[][2] = { { "dk", "dark" }, { "lt", "light" }, { "med", "medium" } };
    for (int i = 0; i < 3; i++) {
        int l = strlen(S[i][0]);
        if (!strncmp(v, S[i][0], l) && v[l] >= 'A' && v[l] <= 'Z') {
            n = sprintf(b, "%s", S[i][1]);
            s += l;
            break;
        }
    }
    for (; *s && n < 38; s++) b[n++] = tolower((u8)*s);
    b[n] = 0;
    color c;
    return css_color(b, 0, &c) ? c | 0xFF000000 : RGB(0x808080);
}

static color one_col(const struct rd *r, const struct xn *k, bool *ok) {  // <a:srgbClr val="…"> with its changes
    const char *v = xa(k, "val"), *n = k->name;
    float c[3], h[3], a = 1;
    color q = 0;
    *ok = true;
    if (!strcmp(n, "srgbClr")) q = RGB(v ? strtoul(v, NULL, 16) & 0xFFFFFF : 0);
    else if (!strcmp(n, "sysClr")) {
        const char *l = xa(k, "lastClr");
        q = l                                                ? RGB(strtoul(l, NULL, 16) & 0xFFFFFF)
            : v && strstr(v, "window") && !strstr(v, "Text") ? RGB(0xFFFFFF)
                                                             : RGB(0);
    } else if (!strcmp(n, "prstClr")) q = v ? named(v) : RGB(0);
    else if (!strcmp(n, "schemeClr")) {
        static const char *const M[] = { "bg1", "tx1", "bg2", "tx2" };
        if (!v) return 0;
        if (!strcmp(v, "phClr")) q = r->ph ? r->ph : RGB(0x808080);
        else {
            int i = -1;
            for (int j = 0; j < 4; j++)
                if (!strcmp(v, M[j])) i = r->map[j];
            for (int j = 0; j < 12 && i < 0; j++)
                if (!strcmp(v, SLOT[j])) i = j < 4 ? j : r->map[j];
            q = i >= 0 && r->t ? r->t->c[i] : RGB(0x808080);
        }
    } else if (!strcmp(n, "scrgbClr")) {
        static const char *const C[] = { "r", "g", "b" };
        q = RGB(0);
        for (int j = 0; j < 3; j++)
            q |= (u32)lround(pow(clampf(frac(k, C[j], 0), 0, 1), 1 / 2.2) * 255) << (16 - 8 * j);
    } else if (!strcmp(n, "hslClr")) {
        h[0] = xnum(k, "hue", 0) / 21600000;
        h[1] = frac(k, "sat", 0);
        h[2] = frac(k, "lum", 0);
        from_hsl(h, c);
        q = RGB((u32)(c[0] * 255 + 0.5f) << 16 | (u32)(c[1] * 255 + 0.5f) << 8 | (u32)(c[2] * 255 + 0.5f));
    } else {
        *ok = false;
        return 0;
    }
    a = (q >> 24) / 255.0f;
    for (int j = 0; j < 3; j++) c[j] = (q >> (16 - 8 * j) & 255) / 255.0f;
    for (const struct xn *m = k->kid; m; m = m->next) {
        if (!m->name) continue;
        const char *t = m->name;
        double x = frac(m, "val", 1);
        if (!strcmp(t, "alpha")) a = x;
        else if (!strcmp(t, "alphaMod")) a *= x;
        else if (!strcmp(t, "alphaOff")) a += x;
        else if (!strcmp(t, "tint"))
            for (int j = 0; j < 3; j++) c[j] = powf(clampf(powf(c[j], 2.2f) * x + 1 - x, 0, 1), 1 / 2.2f);
        else if (!strcmp(t, "shade"))
            for (int j = 0; j < 3; j++) c[j] = powf(clampf(powf(c[j], 2.2f) * x, 0, 1), 1 / 2.2f);
        else if (!strcmp(t, "gray")) c[0] = c[1] = c[2] = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
        else if (!strcmp(t, "inv"))
            for (int j = 0; j < 3; j++) c[j] = 1 - c[j];
        else {
            to_hsl(c, h);
            bool mod = true;
            if (!strcmp(t, "lumMod")) h[2] *= x;
            else if (!strcmp(t, "lumOff")) h[2] += x;
            else if (!strcmp(t, "lum")) h[2] = x;
            else if (!strcmp(t, "satMod")) h[1] *= x;
            else if (!strcmp(t, "satOff")) h[1] += x;
            else if (!strcmp(t, "sat")) h[1] = x;
            else if (!strcmp(t, "hueOff")) h[0] += x * 100000 / 21600000;
            else if (!strcmp(t, "hueMod")) h[0] *= x;
            else mod = false;
            if (mod) from_hsl(h, c);
        }
        for (int j = 0; j < 3; j++) c[j] = isfinite(c[j]) ? clampf(c[j], 0, 1) : 0;
    }
    u32 al = lround(clampf(isfinite(a) ? a : 1, 0, 1) * 255);
    return al ? al << 24 | (u32)(c[0] * 255 + 0.5f) << 16 | (u32)(c[1] * 255 + 0.5f) << 8 | (u32)(c[2] * 255 + 0.5f)
              : 0;
}

static color col_of(const struct rd *r, const struct xn *n, color other) {
    bool ok;
    for (const struct xn *k = n ? n->kid : NULL; k; k = k->next)
        if (k->name) {
            color c = one_col(r, k, &ok);
            if (ok) return c;
        }
    return other;
}

static struct pict *pic_of(struct rd *r, const char *id) {
    const char *p = rel_of(r->rels, id, r->dir);
    if (!p) return NULL;
    for (int i = 0; i < r->npic; i++)
        if (!strcmp(r->pic[i].name, p)) {
            if (r->pic[i].p) r->pic[i].p->ref++;
            return r->pic[i].p;
        }
    r->pic = realloc(r->pic, (r->npic + 1) * sizeof(*r->pic));
    snprintf(r->pic[r->npic].name, 200, "%s", p);
    size_t n;
    char *b = zip_get(r->z, p, &n), x[8];
    const char *e = file_ext(p);
    snprintf(x, sizeof(x), "%s", e ? e : "");
    for (char *c = x; *c; c++) *c = isalnum((u8)*c) ? tolower((u8)*c) : 'x';
    if (!strcmp(x, "jpeg")) strcpy(x, "jpg");
    struct pict *q = b && n ? pict_new(b, n, *x ? x : "png") : NULL;
    free(b);
    if (!q) r->d->lost |= PL_DRAWINGS;
    r->pic[r->npic++].p = q;
    if (q) q->ref++;
    return q;
}

struct fl {
    bool set;
    color a, b;
    float dir;
    struct pict *pic;
    const struct xn *blip;
};

static bool fill_one(struct rd *r, const struct xn *k, struct fl *f) {
    const char *n = k->name;
    if (!strcmp(n, "noFill")) *f = (struct fl){ .set = true };
    else if (!strcmp(n, "solidFill")) *f = (struct fl){ .set = true, .a = col_of(r, k, r->ph) };
    else if (!strcmp(n, "grpFill")) *f = (struct fl){ .set = true, .a = r->gfill };
    else if (!strcmp(n, "pattFill"))
        *f = (struct fl){ .set = true,
            .a = mix(col_of(r, xk(k, "bgClr"), RGB(0xFFFFFF)), col_of(r, xk(k, "fgClr"), RGB(0)), 0.4f) };
    else if (!strcmp(n, "gradFill")) {
        double p0 = 1e9, p1 = -1e9;
        *f = (struct fl){ .set = true, .dir = 90 };
        for (struct xn *g = xk(k, "gsLst/gs"); g; g = xnext(g)) {
            double p = frac(g, "pos", 0);
            color c = col_of(r, g, 0);
            if (p < p0) {
                p0 = p;
                f->a = c;
            }
            if (p > p1) {
                p1 = p;
                f->b = c;
            }
        }
        if (!f->a) f->a = f->b;
        if (f->a == f->b) f->b = 0;
        const struct xn *l = xk(k, "lin");
        if (l) f->dir = clampf(xnum(l, "ang", 0) / 60000, -720, 720);
    } else if (!strcmp(n, "blipFill")) {
        *f = (struct fl){ .set = true, .blip = k };
        f->pic = pic_of(r, xa(xk(k, "blip"), "r:embed"));
        if (!f->pic) f->a = 0;
    } else return false;
    return true;
}

static struct fl fill_in(struct rd *r, const struct xn *n) {
    struct fl f = { 0 };
    for (const struct xn *k = n ? n->kid : NULL; k; k = k->next)
        if (k->name && fill_one(r, k, &f)) break;
    return f;
}

static void line_in(struct rd *r, const struct xn *n, struct obj *o) {
    if (!n) return;
    double w = xnum(n, "w", -1);
    if (w >= 0) o->lw = clampf(pt(w), 0, 400);
    struct fl f = fill_in(r, n);
    if (f.set) {
        o->line = f.a;
        pict_free(f.pic);
    }
    const char *v = xa(xk(n, "prstDash"), "val");
    if (v)
        o->dash = !strcmp(v, "solid")  ? DA_SOLID
            : strcasestr(v, "dashdot") ? DA_DASHDOT
            : strstr(v, "ot")          ? DA_DOT
                                       : DA_DASH;
    else if (xk(n, "custDash")) o->dash = DA_DASH;
    for (int e = 0; e < 2; e++) {
        const char *t = xa(xk(n, e ? "tailEnd" : "headEnd"), "type");
        if (!t) continue;
        int k = !strcmp(t, "none")  ? AH_NONE
            : !strcmp(t, "arrow")   ? AH_OPEN
            : !strcmp(t, "oval")    ? AH_DOT
            : !strcmp(t, "diamond") ? AH_DIAMOND
                                    : AH_ARROW;
        if (e) o->tail = k;
        else o->head = k;
    }
}

static bool shadow_in(const struct xn *n) { return xk(n, "effectLst/outerShdw") != NULL; }

// references to the lists of the theme
static void style_in(struct rd *r, const struct xn *s, struct obj *o, color *text) {
    if (!s) return;
    const struct xn *k = xk(s, "lnRef");
    color was = r->ph;
    int i = xnum(k, "idx", 0);
    if (k && i > 0) {
        r->ph = col_of(r, k, RGB(0x808080));
        o->line = r->ph;
        line_in(r, nth(xk(r->t->fmt, "lnStyleLst"), i - 1), o);
    }
    k = xk(s, "fillRef");
    i = xnum(k, "idx", 0);
    if (k && i > 0) {
        r->ph = col_of(r, k, RGB(0x808080));
        struct fl f = { 0 };
        const struct xn *e =
            nth(xk(r->t->fmt, i > 1000 ? "bgFillStyleLst" : "fillStyleLst"), i > 1000 ? i - 1001 : i - 1);
        if (e && !strcmp(e->name, "blipFill")) e = NULL;
        if (e && fill_one(r, e, &f) && f.a) {
            o->fill = f.a;
            o->fill2 = f.b;
            o->gdir = f.dir;
        } else o->fill = r->ph;
    }
    k = xk(s, "effectRef");
    i = xnum(k, "idx", 0);
    if (k && i > 0) o->shadow = shadow_in(nth(xk(r->t->fmt, "effectStyleLst"), i - 1));
    r->ph = was;
    k = xk(s, "fontRef");
    if (k) *text = col_of(r, k, *text);
}

// ---- reading: shapes ----------------------------------------------------------------------------
static void poly(struct obj *o, int n, const float *p) {
    if (!o->path) o->path = path_new();
    for (int i = 0; i < n; i++) path_add(o->path, i ? 'L' : 'M', p + i * 2);
    path_add(o->path, 'Z', NULL);
    o->shape = SH_PATH;
}

static void ngon(struct obj *o, int n, float in, float turn) {
    float p[128];
    int m = 0;
    n = MIN(n, in < 1 ? 32 : 64);
    for (int i = 0; i < n * (in < 1 ? 2 : 1); i++) {
        float a = -(float)M_PI / 2 + turn + i * 2 * (float)M_PI / (n * (in < 1 ? 2 : 1)),
              q = in < 1 && i & 1 ? in / 2 : 0.5f;
        p[m++] = 0.5f + cosf(a) * q;
        p[m++] = 0.5f + sinf(a) * q;
    }
    poly(o, m / 2, p);
}

static void open_path(struct obj *o, const char *ops, const float *p) {
    if (!o->path) o->path = path_new();
    for (; *ops; ops++) {
        path_add(o->path, *ops, p);
        p += *ops == 'C' ? 6 : 2;
    }
    o->shape = SH_PATH;
    o->fill = o->fill2 = 0;
}

// shapes without an own drawing get one that comes close and keep their name
static void rough(struct obj *o, const char *n);

// v: its adjustments in the order and the measures of PowerPoint
void shape_preset(struct obj *o, const char *n, const double *v, int nv) {
    for (int i = 0; i < SH_PATH; i++)
        if (!strcmp(SHAPES[i].preset, n)) {
            o->shape = i;
            memcpy(o->adj, SHAPES[i].a, sizeof(o->adj));
            for (int k = 0; k < shape_adjs(i) && k < nv; k++)
                o->adj[k] = clampf(v[k] / (shape_angle(i, k) ? 60000 : 100000), -1000, 1000);
            return;
        }
    static const char *const M[][4] = { { "hexagon", "adj", "vf" }, { "star6", "adj", "hf" },
        { "star7", "adj", "hf", "vf" }, { "star10", "adj", "hf" }, { "heptagon", "hf", "vf" }, { "decagon", "vf" },
        { "mathPlus", "adj1" }, { "mathMinus", "adj1" }, { "mathMultiply", "adj1" } };
    int m = 0, t = 0;
    while (t < LEN(M) && strcmp(M[t][0], n)) t++;
    snprintf(o->preset, sizeof(o->preset), "%s", n);
    *o->adjs = 0;
    for (int k = 0; k < nv && k < 8 && m < (int)sizeof(o->adjs) - 24; k++) {
        const char *w = t == LEN(M) ? nv == 1 ? "adj" : sfmt("adj%d", k + 1) : k < 3 ? M[t][k + 1] : NULL;
        if (w) m += snprintf(o->adjs + m, sizeof(o->adjs) - m, "%s=%.0f;", w, clampf(v[k], -1e8, 1e8));
    }
    rough(o, n);
}

static void preset(struct obj *o, const char *n, const struct xn *av) {
    for (int i = 0; i < SH_PATH; i++)
        if (!strcmp(SHAPES[i].preset, n)) {
            o->shape = i;
            memcpy(o->adj, SHAPES[i].a, sizeof(o->adj));
            for (struct xn *g = xk(av, "gd"); g; g = xnext(g)) {
                const char *a = xa(g, "name"), *f = xa(g, "fmla");
                if (!a || !f || strncmp(f, "val ", 4)) continue;
                for (int k = 0; k < shape_adjs(i); k++)
                    if (!strcmp(a, adj_name(i, k)) || (!k && !strcmp(a, "adj")))
                        o->adj[k] = clampf(strtod(f + 4, NULL) / (shape_angle(i, k) ? 60000 : 100000), -1000, 1000);
            }
            return;
        }
    snprintf(o->preset, sizeof(o->preset), "%s", n);
    int m = 0;
    *o->adjs = 0;
    for (struct xn *g = xk(av, "gd"); g; g = xnext(g)) {
        const char *a = xa(g, "name"), *f = xa(g, "fmla");
        if (!a || !f || strncmp(f, "val ", 4) || strpbrk(a, ";=") || strpbrk(f, ";=") ||
            m + strlen(a) + strlen(f) > sizeof(o->adjs) - 4)
            continue;
        m += sprintf(o->adjs + m, "%s=%s;", a, f + 4);
    }
    rough(o, n);
}

static void rough(struct obj *o, const char *n) {  // a shape that we do not have: something like it
    static const struct {
        const char *n;
        u8 sh;
        float a;
    } A[] = { { "flowChartAlternateProcess", SH_ROUND, 0.16667f }, { "flowChartDecision", SH_DIAMOND },
        { "flowChartInputOutput", SH_PARA, 0.2f }, { "flowChartTerminator", SH_ROUND, 0.5f },
        { "flowChartConnector", SH_ELLIPSE }, { "flowChartOr", SH_ELLIPSE }, { "flowChartSummingJunction", SH_ELLIPSE },
        { "flowChartPreparation", SH_HEXAGON, 0.25f }, { "flowChartMagneticDisk", SH_CAN, 0.33f },
        { "flowChartExtract", SH_TRIANGLE, 0.5f }, { "flowChartDocument", SH_RECT },
        { "round1Rect", SH_ROUND, 0.16667f }, { "round2DiagRect", SH_ROUND, 0.16667f },
        { "snip1Rect", SH_OCTAGON, 0.1f }, { "snip2SameRect", SH_OCTAGON, 0.16667f },
        { "snip2DiagRect", SH_OCTAGON, 0.16667f }, { "snipRoundRect", SH_ROUND, 0.16667f },
        { "plaque", SH_ROUND, 0.16667f }, { "mathPlus", SH_PLUS, 0.38f }, { "cloudCallout", SH_CLOUD },
        { "notchedRightArrow", SH_RIGHT, 0.5f }, { "stripedRightArrow", SH_RIGHT, 0.5f },
        { "bentArrow", SH_RIGHT, 0.5f }, { "curvedRightArrow", SH_RIGHT, 0.5f }, { "smileyFace", SH_ELLIPSE },
        { "sun", SH_STAR8, 0.3f }, { "noSmoking", SH_DONUT, 0.18f }, { "doubleWave", SH_WAVE, 0.0625f },
        { "wedgeRectCallout", SH_BUBBLE }, { "chord", SH_PIE }, { "flowChartDelay", SH_ROUND, 0.5f },
        { "ellipseRibbon", SH_RECT }, { "flowChartMultidocument", SH_RECT } };
    for (int i = 0; i < LEN(A); i++)
        if (!strcmp(n, A[i].n)) {
            o->shape = A[i].sh;
            memcpy(o->adj, SHAPES[o->shape].a, sizeof(o->adj));
            if (A[i].a) o->adj[0] = A[i].a;
            if (!strcmp(n, "wedgeRectCallout")) o->adj[2] = 0;
            return;
        }
    int k = 0;
    if (sscanf(n, "star%d", &k) == 1 && k > 2 && k <= 32) {
        ngon(o, k, 0.7f, 0);
        return;
    }
    if (sscanf(n, "gear%d", &k) == 1 && k > 2 && k <= 32) {
        ngon(o, k, 0.8f, 0);
        return;
    }
    if (!strncmp(n, "irregularSeal", 13)) {
        ngon(o, 12, 0.62f, 0.2f);
        return;
    }
    if (!strcmp(n, "heptagon")) {
        ngon(o, 7, 1, 0);
        return;
    }
    if (!strcmp(n, "decagon")) {
        ngon(o, 10, 1, 0.3142f);
        return;
    }
    if (!strcmp(n, "dodecagon")) {
        ngon(o, 12, 1, 0.2618f);
        return;
    }
#define IS(s) (!strcmp(n, s))
#define PL(...)                                    \
    do {                                           \
        static const float p_[] = { __VA_ARGS__ }; \
        poly(o, LEN(p_) / 2, p_);                  \
        return;                                    \
    } while (0)
#define OP(ops, ...)                               \
    do {                                           \
        static const float p_[] = { __VA_ARGS__ }; \
        open_path(o, ops, p_);                     \
        return;                                    \
    } while (0)
    if (IS("flowChartMerge")) PL(0, 0, 1, 0, 0.5f, 1);
    if (IS("flowChartManualOperation") || IS("funnel")) PL(0, 0, 1, 0, 0.8f, 1, 0.2f, 1);
    if (IS("flowChartManualInput")) PL(0, 0.2f, 1, 0, 1, 1, 0, 1);
    if (IS("flowChartOffpageConnector")) PL(0, 0, 1, 0, 1, 0.8f, 0.5f, 1, 0, 0.8f);
    if (IS("flowChartPunchedCard")) PL(0.2f, 0, 1, 0, 1, 1, 0, 1, 0, 0.2f);
    if (IS("flowChartCollate")) PL(0, 0, 1, 0, 0, 1, 1, 1);
    if (IS("flowChartSort")) PL(0.5f, 0, 1, 0.5f, 0.5f, 1, 0, 0.5f);
    if (IS("mathMinus")) PL(0.13f, 0.38f, 0.87f, 0.38f, 0.87f, 0.62f, 0.13f, 0.62f);
    if (IS("mathMultiply"))
        PL(0.17f, 0.31f, 0.31f, 0.17f, 0.5f, 0.36f, 0.69f, 0.17f, 0.83f, 0.31f, 0.64f, 0.5f, 0.83f, 0.69f, 0.69f, 0.83f,
            0.5f, 0.64f, 0.31f, 0.83f, 0.17f, 0.69f, 0.36f, 0.5f);
    if (IS("mathEqual")) {
        static const float p[] = { 0.13f, 0.24f, 0.87f, 0.24f, 0.87f, 0.45f, 0.13f, 0.45f },
                           q[] = { 0.13f, 0.55f, 0.87f, 0.55f, 0.87f, 0.76f, 0.13f, 0.76f };
        poly(o, 4, p);
        poly(o, 4, q);
        return;
    }
    if (IS("upDownArrow"))
        PL(0.5f, 0, 1, 0.25f, 0.75f, 0.25f, 0.75f, 0.75f, 1, 0.75f, 0.5f, 1, 0, 0.75f, 0.25f, 0.75f, 0.25f, 0.25f, 0,
            0.25f);
    if (IS("quadArrow"))
        PL(0.5f, 0, 0.72f, 0.22f, 0.61f, 0.22f, 0.61f, 0.39f, 0.78f, 0.39f, 0.78f, 0.28f, 1, 0.5f, 0.78f, 0.72f, 0.78f,
            0.61f, 0.61f, 0.61f, 0.61f, 0.78f, 0.72f, 0.78f, 0.5f, 1, 0.28f, 0.78f, 0.39f, 0.78f, 0.39f, 0.61f, 0.22f,
            0.61f, 0.22f, 0.72f, 0, 0.5f, 0.22f, 0.28f, 0.22f, 0.39f, 0.39f, 0.39f, 0.39f, 0.22f, 0.28f, 0.22f);
    if (IS("halfFrame")) PL(0, 0, 1, 0, 0.67f, 0.33f, 0.33f, 0.33f, 0.33f, 0.67f, 0, 1);
    if (IS("corner")) PL(0, 0, 0.5f, 0, 0.5f, 0.5f, 1, 0.5f, 1, 1, 0, 1);
    if (IS("diagStripe")) PL(0.5f, 0, 1, 0, 0, 1, 0, 0.5f);
    if (IS("bentUpArrow"))
        PL(0, 0.75f, 0.62f, 0.75f, 0.62f, 0.25f, 0.5f, 0.25f, 0.75f, 0, 1, 0.25f, 0.88f, 0.25f, 0.88f, 1, 0, 1);
    if (IS("leftUpArrow"))
        PL(0, 0.75f, 0.25f, 0.5f, 0.25f, 0.62f, 0.62f, 0.62f, 0.62f, 0.25f, 0.5f, 0.25f, 0.75f, 0, 1, 0.25f, 0.88f,
            0.25f, 0.88f, 0.88f, 0.25f, 0.88f, 0.25f, 1);
    if (IS("leftBracket")) OP("MCLC", 1, 0, 0.45f, 0, 0, 0.04f, 0, 0.08f, 0, 0.92f, 0, 0.96f, 0.45f, 1, 1, 1);
    if (IS("rightBracket")) OP("MCLC", 0, 0, 0.55f, 0, 1, 0.04f, 1, 0.08f, 1, 0.92f, 1, 0.96f, 0.55f, 1, 0, 1);
    if (IS("bracketPair"))
        OP("MCLCMCLC", 0.12f, 0, 0.05f, 0, 0, 0.07f, 0, 0.16f, 0, 0.84f, 0, 0.93f, 0.05f, 1, 0.12f, 1, 0.88f, 0, 0.95f,
            0, 1, 0.07f, 1, 0.16f, 1, 0.84f, 1, 0.93f, 0.95f, 1, 0.88f, 1);
    if (IS("leftBrace"))
        OP("MCLCCLC", 1, 0, 0.72f, 0, 0.5f, 0.04f, 0.5f, 0.08f, 0.5f, 0.42f, 0.5f, 0.46f, 0.28f, 0.5f, 0, 0.5f, 0.28f,
            0.5f, 0.5f, 0.54f, 0.5f, 0.58f, 0.5f, 0.92f, 0.5f, 0.96f, 0.72f, 1, 1, 1);
    if (IS("rightBrace"))
        OP("MCLCCLC", 0, 0, 0.28f, 0, 0.5f, 0.04f, 0.5f, 0.08f, 0.5f, 0.42f, 0.5f, 0.46f, 0.72f, 0.5f, 1, 0.5f, 0.72f,
            0.5f, 0.5f, 0.54f, 0.5f, 0.58f, 0.5f, 0.92f, 0.5f, 0.96f, 0.28f, 1, 0, 1);
    if (IS("bracePair"))
        OP("MCLCCLCMCLCCLC", 0.16f, 0, 0.11f, 0, 0.08f, 0.04f, 0.08f, 0.08f, 0.08f, 0.42f, 0.08f, 0.46f, 0.04f, 0.5f, 0,
            0.5f, 0.04f, 0.5f, 0.08f, 0.54f, 0.08f, 0.58f, 0.08f, 0.92f, 0.08f, 0.96f, 0.11f, 1, 0.16f, 1, 0.84f, 0,
            0.89f, 0, 0.92f, 0.04f, 0.92f, 0.08f, 0.92f, 0.42f, 0.92f, 0.46f, 0.96f, 0.5f, 1, 0.5f, 0.96f, 0.5f, 0.92f,
            0.54f, 0.92f, 0.58f, 0.92f, 0.92f, 0.92f, 0.96f, 0.89f, 1, 0.84f, 1);
    o->shape = SH_RECT;
#undef IS
#undef PL
#undef OP
}

struct guides {
    struct {
        char n[24];
        double v;
    } g[400];
    int n;
};

static double guide(const struct guides *q, const char *s) {
    char *e;
    double v = strtod(s, &e);
    if (e != s && !*e) return isfinite(v) ? v : 0;
    for (int i = q->n - 1; i >= 0; i--)
        if (!strcmp(q->g[i].n, s)) return q->g[i].v;
    return 0;
}

static void guide_add(struct guides *q, const char *n, double v) {
    if (q->n < LEN(q->g)) {
        snprintf(q->g[q->n].n, sizeof(q->g[0].n), "%s", n);
        q->g[q->n++].v = isfinite(v) ? clampf(v, -1e9f, 1e9f) : 0;
    }
}

static void guide_fmla(struct guides *q, const char *n, const char *f) {
    char b[160], *t[5] = { 0 };
    int k = 0;
    snprintf(b, sizeof(b), "%s", f);
    for (char *s = b; *s && k < 5;) {
        while (*s == ' ') s++;
        if (!*s) break;
        t[k++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = 0;
    }
    if (!k) return;
    double x = k > 1 ? guide(q, t[1]) : 0, y = k > 2 ? guide(q, t[2]) : 0, z = k > 3 ? guide(q, t[3]) : 0, v = 0,
           A = M_PI / 10800000;
    const char *o = t[0];
    if (!strcmp(o, "val")) v = x;
    else if (!strcmp(o, "*/")) v = z ? x * y / z : 0;
    else if (!strcmp(o, "+-")) v = x + y - z;
    else if (!strcmp(o, "+/")) v = z ? (x + y) / z : 0;
    else if (!strcmp(o, "?:")) v = x > 0 ? y : z;
    else if (!strcmp(o, "abs")) v = fabs(x);
    else if (!strcmp(o, "sqrt")) v = x > 0 ? sqrt(x) : 0;
    else if (!strcmp(o, "max")) v = MAX(x, y);
    else if (!strcmp(o, "min")) v = MIN(x, y);
    else if (!strcmp(o, "mod")) v = sqrt(x * x + y * y + z * z);
    else if (!strcmp(o, "pin")) v = y < x ? x : y > z ? z : y;
    else if (!strcmp(o, "sin")) v = x * sin(y * A);
    else if (!strcmp(o, "cos")) v = x * cos(y * A);
    else if (!strcmp(o, "tan")) v = x * tan(y * A);
    else if (!strcmp(o, "at2")) v = atan2(y, x) / A;
    else if (!strcmp(o, "cat2")) v = x * cos(atan2(z, y));
    else if (!strcmp(o, "sat2")) v = x * sin(atan2(z, y));
    guide_add(q, n, v);
}

static void custom(struct obj *o, const struct xn *g) {  // <a:custGeom>: any outline, also with formulas
    double w = MAX(1, o->w * EMU), h = MAX(1, o->h * EMU), ss = MIN(w, h), ls = MAX(w, h);
    struct guides *q = malloc(sizeof(*q));
    q->n = 0;
    static const struct {
        const char *n;
        u8 k;
        double v;
    } B[] = { { "l", 0, 0 }, { "t", 0, 0 }, { "r", 1, 1 }, { "w", 1, 1 }, { "b", 2, 1 }, { "h", 2, 1 }, { "hc", 1, 2 },
        { "vc", 2, 2 }, { "ss", 3, 1 }, { "ls", 4, 1 }, { "cd2", 0, 10800000 }, { "cd4", 0, 5400000 },
        { "cd8", 0, 2700000 }, { "3cd4", 0, 16200000 }, { "3cd8", 0, 8100000 }, { "5cd8", 0, 13500000 },
        { "7cd8", 0, 18900000 } };
    for (int i = 0; i < LEN(B); i++)
        guide_add(q, B[i].n,
            B[i].k == 0 ? B[i].v
                        : (B[i].k == 1          ? w
                                  : B[i].k == 2 ? h
                                  : B[i].k == 3 ? ss
                                                : ls) /
                    B[i].v);
    static const u8 D[] = { 2, 3, 4, 5, 6, 8, 10, 12, 16, 32 };
    for (int i = 0; i < LEN(D); i++) {
        char n[12];
        snprintf(n, sizeof(n), "wd%d", D[i]);
        guide_add(q, n, w / D[i]);
        snprintf(n, sizeof(n), "hd%d", D[i]);
        guide_add(q, n, h / D[i]);
        snprintf(n, sizeof(n), "ssd%d", D[i]);
        guide_add(q, n, ss / D[i]);
    }
    for (int l = 0; l < 2; l++)
        for (struct xn *k = xk(g, l ? "gdLst/gd" : "avLst/gd"); k; k = xnext(k))
            if (xa(k, "name") && xa(k, "fmla")) guide_fmla(q, xa(k, "name"), xa(k, "fmla"));
    if (o->path) path_free(o->path);
    o->path = path_new();
    o->shape = SH_PATH;
#define PT(n, a) ((n) && xa(n, a) ? guide(q, xa(n, a)) : 0)
    for (struct xn *p = xk(g, "pathLst/path"); p; p = xnext(p)) {
        double pw = xnum(p, "w", 0), ph = xnum(p, "h", 0), cx = 0, cy = 0;
        if (pw <= 0) pw = w;
        if (ph <= 0) ph = h;
        for (struct xn *k = p->kid; k; k = k->next) {
            if (!k->name) continue;
            float c[6];
            struct xn *a = xk(k, "pt"), *b = a ? xnext(a) : NULL, *d = b ? xnext(b) : NULL;
            const char *n = k->name;
#define END(e)           \
    do {                 \
        cx = PT(e, "x"); \
        cy = PT(e, "y"); \
    } while (0)
            if (!strcmp(n, "close")) path_add(o->path, 'Z', NULL);
            else if (!strcmp(n, "moveTo") || !strcmp(n, "lnTo")) {
                END(a);
                c[0] = cx / pw;
                c[1] = cy / ph;
                path_add(o->path, *n == 'm' ? 'M' : 'L', c);
            } else if (!strcmp(n, "cubicBezTo") && d) {
                c[0] = PT(a, "x") / pw;
                c[1] = PT(a, "y") / ph;
                c[2] = PT(b, "x") / pw;
                c[3] = PT(b, "y") / ph;
                END(d);
                c[4] = cx / pw;
                c[5] = cy / ph;
                path_add(o->path, 'C', c);
            } else if (!strcmp(n, "quadBezTo") && b) {
                double x = PT(a, "x"), y = PT(a, "y"), x0 = cx, y0 = cy;
                END(b);
                c[0] = (x0 + 2 * x) / 3 / pw;
                c[1] = (y0 + 2 * y) / 3 / ph;
                c[2] = (cx + 2 * x) / 3 / pw;
                c[3] = (cy + 2 * y) / 3 / ph;
                c[4] = cx / pw;
                c[5] = cy / ph;
                path_add(o->path, 'C', c);
            } else if (!strcmp(n, "arcTo")) {
                double rx = PT(k, "wR"), ry = PT(k, "hR"), s = PT(k, "stAng") * M_PI / 10800000,
                       e = clampf(PT(k, "swAng"), -43200000, 43200000) * M_PI / 10800000;
                if (rx > 0 && ry > 0) { s = atan2(rx * sin(s), ry * cos(s)); }
                double ox = cx - rx * cos(s), oy = cy - ry * sin(s);
                int m = ceil(fabs(e) / (M_PI / 2) - 1e-6);
                double st = m ? e / m : 0, f = 4.0 / 3 * tan(st / 4);
                for (int i = 0; i < m; i++) {
                    double t0 = s + i * st, t1 = t0 + st;
                    c[0] = (ox + rx * (cos(t0) - f * sin(t0))) / pw;
                    c[1] = (oy + ry * (sin(t0) + f * cos(t0))) / ph;
                    c[2] = (ox + rx * (cos(t1) + f * sin(t1))) / pw;
                    c[3] = (oy + ry * (sin(t1) - f * cos(t1))) / ph;
                    cx = ox + rx * cos(t1);
                    cy = oy + ry * sin(t1);
                    c[4] = cx / pw;
                    c[5] = cy / ph;
                    path_add(o->path, 'C', c);
                }
            }
        }
    }
#undef PT
#undef END
    free(q);
}

static bool xfrm_in(const struct xn *x, struct obj *o) {
    if (!x) return false;
    const struct xn *f = xk(x, "off"), *e = xk(x, "ext");
    if (f || e) {
        o->x = pt(xnum(f, "x", 0));
        o->y = pt(xnum(f, "y", 0));
        o->w = MAX(0, pt(xnum(e, "cx", 0)));
        o->h = MAX(0, pt(xnum(e, "cy", 0)));
    }
    o->rot = fmod(xnum(x, "rot", 0) / 60000, 360);
    if (o->rot < 0) o->rot += 360;
    o->mx = yes(xa(x, "flipH"));
    o->my = yes(xa(x, "flipV"));
    return f || e;
}

static void shape_in(struct rd *r, const struct xn *sp, struct obj *o) {
    const struct xn *g = xk(sp, "prstGeom");
    if (g && xa(g, "prst")) preset(o, xa(g, "prst"), xk(g, "avLst"));
    else if ((g = xk(sp, "custGeom"))) custom(o, g);
    struct fl f = fill_in(r, sp);
    if (f.set) {
        o->fill = f.a;
        o->fill2 = f.b;
        o->gdir = f.dir;
        if (f.pic) {
            pict_free(o->pic);
            o->pic = f.pic;
        }
    }
    line_in(r, xk(sp, "ln"), o);
    if (xk(sp, "effectLst")) o->shadow = shadow_in(sp);
    if (o->shape == SH_PATH && o->path && *o->preset && (!o->path->n || !memchr(o->path->op, 'Z', o->path->n)))
        o->fill = o->fill2 = 0;
}

// ---- reading: text ------------------------------------------------------------------------------
static void font_in(const struct rd *r, char *o, const char *n) {
    if (!n || !*n) return;
    if (*n == '+' && r->t) n = n[1] == 'm' && n[2] == 'j' ? r->t->head : r->t->body;
    snprintf(o, 48, "%s", n);
}

static void rpr_in(struct rd *r, struct lv *v, const struct xn *n) {
    if (!n) return;
    const char *a;
    double s = xnum(n, "sz", 0);
    if (s > 0) v->size = clampf(s / 100, 1, 400);
    if ((a = xa(n, "b"))) v->fl = yes(a) ? v->fl | C_BOLD : v->fl & ~C_BOLD;
    if ((a = xa(n, "i"))) v->fl = yes(a) ? v->fl | C_ITALIC : v->fl & ~C_ITALIC;
    if ((a = xa(n, "u"))) v->fl = strcmp(a, "none") ? v->fl | C_UNDER : v->fl & ~C_UNDER;
    if ((a = xa(n, "strike"))) v->fl = strcmp(a, "noStrike") ? v->fl | C_STRIKE : v->fl & ~C_STRIKE;
    if ((a = xa(n, "cap"))) v->caps = !strcmp(a, "all");
    if (xa(n, "baseline")) {
        double b = frac(n, "baseline", 0);
        v->fl &= ~(C_SUPER | C_SUB);
        if (b > 0) v->fl |= C_SUPER;
        if (b < 0) v->fl |= C_SUB;
    }
    struct fl f = { 0 };
    for (const struct xn *k = n->kid; k; k = k->next) {
        if (!k->name) continue;
        if (!strcmp(k->name, "latin")) font_in(r, v->font, xa(k, "typeface"));
        else if (!strcmp(k->name, "highlight")) v->hi = col_of(r, k, 0);
        else if (strstr(k->name, "Fill") && strcmp(k->name, "blipFill") && !f.set) fill_one(r, k, &f);
    }
    if (f.set && f.a) v->col = f.a;
}

static void space_in(const struct xn *n, float *v, bool *pct) {
    const struct xn *a = xk(n, "spcPts"), *b = xk(n, "spcPct");
    if (a) {
        *v = clampf(xnum(a, "val", 0) / 100, 0, 600);
        *pct = false;
    } else if (b) {
        *v = clampf(frac(b, "val", 0), 0, 20);
        *pct = true;
    }
}

static void ppr_in(struct rd *r, struct lv *v, const struct xn *n) {
    if (!n) return;
    const char *a;
    if (xa(n, "marL")) v->ml = clampf(pt(xnum(n, "marL", 0)), 0, 2000);
    if (xa(n, "indent")) v->in = clampf(pt(xnum(n, "indent", 0)), -2000, 2000);
    if (xa(n, "defTabSz")) v->tabs = clampf(pt(xnum(n, "defTabSz", 914400)), 4, 400);
    if ((a = xa(n, "algn")))
        v->al = !strcmp(a, "ctr")                      ? A_CENTER
            : !strcmp(a, "r")                          ? A_RIGHT
            : !strcmp(a, "just") || !strcmp(a, "dist") ? A_JUSTIFY
                                                       : A_LEFT;
    for (const struct xn *k = n->kid; k; k = k->next) {
        const char *t = k->name;
        if (!t) continue;
        if (!strcmp(t, "lnSpc")) {
            bool pc = !v->lp;
            space_in(k, &v->line, &pc);
            v->lp = !pc;
        } else if (!strcmp(t, "spcBef")) space_in(k, &v->before, &v->pb);
        else if (!strcmp(t, "spcAft")) space_in(k, &v->after, &v->pa);
        else if (!strcmp(t, "buNone")) v->list = LS_NONE;
        else if (!strcmp(t, "buAutoNum")) {
            v->list = LS_NUMBER;
            v->sign = list_pptx_mark(xa(k, "type"), v->level);
            v->start = CLAMP((int)xnum(k, "startAt", 0), 0, 60000);
        } else if (!strcmp(t, "buBlip")) v->list = LS_BULLET;
        else if (!strcmp(t, "buClr")) v->mark = col_of(r, k, v->mark);
        else if (!strcmp(t, "buClrTx")) v->mark = 0;
        else if (!strcmp(t, "defRPr")) rpr_in(r, v, k);
        else if (!strcmp(t, "tabLst")) {
            memset(v->tab, 0, sizeof(v->tab));
            for (const struct xn *q = xk(k, "tab"); q; q = xnext(q)) {
                float at = pt(xnum(q, "pos", 0));
                a = xa(q, "algn") ? xa(q, "algn") : "l";
                if (at > 0 && at < 2000)
                    tab_put(v->tab, at,
                        !strcmp(a, "ctr")       ? TS_CENTER
                            : !strcmp(a, "r")   ? TS_RIGHT
                            : !strcmp(a, "dec") ? TS_POINT
                                                : TS_LEFT,
                        TL_NONE);
            }
        } else if (!strcmp(t, "buChar")) {
            a = xa(k, "char");
            int m = list_sign_of(a, v->level);
            v->checked = m == -2;
            v->list = m < 0 ? LS_CHECK : LS_BULLET;
            v->sign = MAX(m, 0);
        }
    }
}

static void levels_in(struct rd *r, struct lv *L, const struct xn *n) {
    if (!n) return;
    const struct xn *d = xk(n, "defPPr");
    for (int i = 0; i < 9; i++) {
        char t[12];
        snprintf(t, sizeof(t), "lvl%dpPr", i + 1);
        L[i].level = i;
        if (d) ppr_in(r, &L[i], d);
        ppr_in(r, &L[i], xk(n, t));
    }
}

static void body_in(const struct xn *n, struct obj *o, char *vert) {
    if (!n) return;
    const char *a;
    if (xa(n, "lIns")) o->ml = clampf(pt(xnum(n, "lIns", 0)), 0, 2000);
    if (xa(n, "tIns")) o->mt = clampf(pt(xnum(n, "tIns", 0)), 0, 2000);
    if (xa(n, "rIns")) o->mr = clampf(pt(xnum(n, "rIns", 0)), 0, 2000);
    if (xa(n, "bIns")) o->mb = clampf(pt(xnum(n, "bIns", 0)), 0, 2000);
    if ((a = xa(n, "anchor"))) o->va = *a == 'c' ? VA_M : *a == 'b' ? VA_B : VA_T;
    if ((a = xa(n, "wrap"))) o->nowrap = !strcmp(a, "none");
    if ((a = xa(n, "vert"))) *vert = !strcmp(a, "vert270") ? 2 : !strcmp(a, "vert") || !strcmp(a, "eaVert") ? 1 : 0;
    if (xk(n, "normAutofit")) o->fit = FIT_SHRINK;
    else if (xk(n, "spAutoFit")) o->fit = FIT_GROW;
    else if (xk(n, "noAutofit")) o->fit = FIT_NONE;
}

// where <a:hlinkClick> leads: an address, "#next" or "#uid"
static const char *link_in(struct rd *r, const struct xn *k) {
    if (!k) return NULL;
    const char *a = xa(k, "action"), *id = xa(k, "r:id");
    if (a)
        for (int i = 0; i < 4; i++)
            if (strstr(a, JUMP[i][1])) return JUMP[i][0];
    if (!id || !*id) {
        if (a && strcmp(a, "ppaction://noaction")) r->d->lost |= PL_LINKS;
        return NULL;
    }
    for (struct xn *q = r->rels ? xk(r->rels->root, "Relationships/Relationship") : NULL; q; q = xnext(q)) {
        const char *i = xa(q, "Id"), *t = xa(q, "Target"), *ty = xa(q, "Type");
        if (!i || !t || strcmp(i, id)) continue;
        if (ty && !strcmp(ty + MAX(0, (int)strlen(ty) - 6), "/slide")) {
            const char *p = rel_path(r->dir, t);
            for (int s = 0; s < r->ns; s++)
                if (!strcmp(r->parts[s], p)) return sfmt("#%u", r->uid0 + s);
            return NULL;
        }
        if (a && strstr(a, "ppaction://hlinkfile")) {
            r->d->lost |= PL_LINKS;
            return NULL;
        }
        return strlen(t) < 2000 ? t : NULL;
    }
    return NULL;
}

static void clean(struct str *o, const char *s, bool caps) {
    for (; *s;) {
        u32 c;
        int n = utf8_get(s, &c);
        if (n < 1) break;
        if (c == '\n' || c == '\r') c = ' ';
        if (caps) c = upper_cp(c);
        if (c >= 32 || c == '\t') {
            char b[8];
            put(o, b, utf8_put(b, c));
        } else if (c == 11) put(o, "\v", 1);
        s += n;
    }
}

static float line_of(const struct lv *v) {
    return v->lp ? clampf(v->line / (MAX(v->size, 1) * 1.2f), 0.3f, 6) : clampf(v->line, 0.3f, 6);
}

static color own_col(const struct rdoc *t, color c) { return c == t->ink ? 0 : c; }

static void para_in(struct rd *r, struct rdoc *t, const struct xn *n, const struct lv *L, struct pattr *cell) {
    const struct xn *pp = xk(n, "pPr");
    int l = CLAMP((int)xnum(pp, "lvl", 0), 0, 8);
    struct lv v = L[l];
    v.level = l;
    ppr_in(r, &v, pp);
    struct para *p = rp_new(t, 0);
    struct pattr *a = &p->a;
    if (cell) *a = *cell;
    a->align = v.al;
    memcpy(a->tab, v.tab, sizeof(a->tab));
    a->list = v.list;
    a->level = l;
    a->checked = v.checked;
    a->mark = v.sign;
    a->start = v.list == LS_NUMBER ? v.start : 0;
    for (int i = t->np - 1; i >= 0 && a->start; i--) {  // every entry of the list has the number of the first one
        const struct pattr *q = &t->p[i]->a;
        if (q->list && q->level > l && same_box(q, a)) continue;
        if (q->list == LS_NUMBER && q->level == l && q->mark == a->mark && same_box(q, a)) a->start = 0;
        break;
    }
    if (a->list) {
        float m = v.ml;
        if (v.in >= 0) m = v.ml + v.in + 14;
        a->left = m - t->step * (l + 1);
        a->first = 0;
    } else {
        a->left = v.ml;
        a->first = MAX(v.in, -v.ml);
    }
    float fs = v.size * 1.2f;
    if (!cell) {
        a->before = v.pb ? v.before * fs : v.before;
        a->after = v.pa ? v.after * fs : v.after;
    }
    a->line = line_of(&v);
    bool any = false;
    p->r[0].a = (struct cattr){
        .size = lround(v.size * 2), .font = rd_font(t, v.font), .fl = v.fl, .col = own_col(t, v.col), .hi = v.hi
    };
    for (const struct xn *k = n->kid; k && r->left > 0; k = k->next) {
        const char *q = k->name;
        if (!q) continue;
        bool br = !strcmp(q, "br");
        if (!br && strcmp(q, "r") && strcmp(q, "fld")) {
            if (!strcmp(q, "AlternateContent") || !strcmp(q, "m")) r->d->lost |= PL_DRAWINGS;
            continue;
        }
        struct lv w = v;
        const struct xn *rp = xk(k, "rPr");
        rpr_in(r, &w, rp);
        struct cattr c = {
            .size = lround(w.size * 2), .font = rd_font(t, w.font), .fl = w.fl, .col = own_col(t, w.col), .hi = w.hi
        };
        const char *u = link_in(r, xk(rp, "hlinkClick"));
        if (u) {
            c.link = rd_link(t, u);
            c.col = t->lcol;
            c.fl |= C_UNDER;
        }
        struct str o = { 0 }, raw = { 0 };
        if (br) put(&o, "\v", 1);
        else {
            xtext(xk(k, "t"), &raw);
            if (raw.n) clean(&o, raw.b, w.caps);
        }
        if (o.n) {
            r->left -= o.n;
            rp_add(p, o.b, o.n, c);
            any = true;
        }
        free(o.b);
        free(raw.b);
    }
    if (!any) {
        struct lv w = v;
        rpr_in(r, &w, xk(n, "endParaRPr"));
        p->r[0].a = (struct cattr){
            .size = lround(w.size * 2), .font = rd_font(t, w.font), .fl = w.fl, .col = own_col(t, w.col)
        };
    }
    r->left -= 8;
    rd_push(t, p);
}

// ink 0: what most of the letters have
static struct rdoc *text_in_box(struct rd *r, const struct xn *tx, const struct lv *L, color ink, bool sizes) {
    struct rdoc *t = box_text(L[0].font, L[0].size, L[0].fl, 0, L[0].al, 0, line_of(&L[0]));
    t->ink = ink ? ink : L[0].col;
    t->tabs = L[0].tabs > 0 ? L[0].tabs : 72;
    t->lcol = r->t ? r->t->c[10] : 0;
    t->mark = L[0].mark;
    struct rstyle *s = &t->st[0];
    s->c.col = own_col(t, L[0].col);
    s->p.list = L[0].list;
    float fs = L[0].size * 1.2f;
    s->p.before = L[0].pb ? L[0].before * fs : L[0].before;
    s->p.after = L[0].pa ? L[0].after * fs : L[0].after;
    float step = 0;
    if (L[0].list && L[0].in < 0) step = -L[0].in;
    for (struct xn *p = xk(tx, "p"); p && step <= 0; p = xnext(p)) {
        const struct xn *pp = xk(p, "pPr");
        struct lv v = L[CLAMP((int)xnum(pp, "lvl", 0), 0, 8)];
        ppr_in(r, &v, pp);
        if (v.list && v.in < 0) step = -v.in;
        if (!t->mark && v.list) t->mark = v.mark;
    }
    t->step = step > 0 ? clampf(step, 8, 90) : 22;
    if (!s->p.list) {
        s->p.left = L[0].ml;
        s->p.first = MAX(L[0].in, -L[0].ml);
    } else s->p.left = L[0].ml - (L[0].in < 0 ? t->step : 0);
    if (s->p.list && fabsf(s->p.left) < 0.05f) s->p.left = 0;
    if (sizes)
        for (int i = 0; i < 9; i++) t->lsize[i] = lround(L[i].size * 2);
    rp_free(t->p[0]);
    t->np = 0;
    for (struct xn *p = xk(tx, "p"); p && r->left > 0; p = xnext(p)) para_in(r, t, p, L, NULL);
    if (!t->np) {
        struct para *p = rp_new(t, 0);
        rd_push(t, p);
    }
    for (int i = 0; i < t->np; i++)
        if (fabsf(t->p[i]->a.left) < 0.05f) t->p[i]->a.left = 0;
    rd_ready(t);
    return t;
}

// ---- reading: objects ---------------------------------------------------------------------------
static const struct xn *ph_of(const struct xn *n) {
    static const char *const N[] = { "nvSpPr/nvPr/ph", "nvPicPr/nvPr/ph", "nvGraphicFramePr/nvPr/ph" };
    for (int i = 0; i < 3; i++) {
        const struct xn *p = xk(n, N[i]);
        if (p) return p;
    }
    return NULL;
}

static const char *kind_of(const struct xn *ph) {
    const char *t = xa(ph, "type");
    if (!t) return "body";
    if (!strcmp(t, "ctrTitle")) return "title";
    static const char *const S[] = { "title", "dt", "ftr", "sldNum", "hdr", "sldImg" };
    for (int i = 0; i < LEN(S); i++)
        if (!strcmp(t, S[i])) return S[i];
    return "body";
}

static int role_in(const struct xn *ph) {
    const char *t = xa(ph, "type"), *k = kind_of(ph);
    return !strcmp(k, "title") ? RO_TITLE
        : !strcmp(k, "sldNum") ? RO_NUM
        : !strcmp(k, "ftr")    ? RO_FOOT
        : !strcmp(k, "body")   ? t && !strcmp(t, "subTitle") ? RO_SUB
            : t && !strcmp(t, "pic")                       ? RO_PIC
                                                           : RO_BODY
                               : RO_NONE;
}

static const struct xn *find_ph(const struct xn *tree, const struct xn *ph, bool master) {
    const char *k = kind_of(ph), *i = xa(ph, "idx");
    const struct xn *near_ = NULL;
    if (!i) i = "0";
    for (const struct xn *s = tree ? tree->kid : NULL; s; s = s->next) {
        const struct xn *q = s->name ? ph_of(s) : NULL;
        if (!q || strcmp(kind_of(q), k)) continue;
        const char *j = xa(q, "idx");
        if (!master && !strcmp(j ? j : "0", i)) return s;
        if (!near_ && (master || strcmp(k, "body") || !xa(ph, "idx"))) near_ = s;
    }
    return near_;
}

static void part_open(struct rd *r, const char *part, const struct xml *rels, const struct master *m) {
    r->rels = rels;
    snprintf(r->dir, sizeof(r->dir), "%s", part);
    char *s = strrchr(r->dir, '/');
    if (s) *s = 0;
    if (m) {
        r->t = &m->t;
        r->map = m->map;
    }
}

// where the objects go; l: the layout they take their places from
struct ctx {
    struct slide *s;
    struct lay *l;
    const struct layout *lay;
    color ink;
    bool layout;
};

static void frame_in(struct rd *r, struct ctx *c, const struct xn *n);
static bool same(float a, float b) { return fabsf(a - b) < 0.6f; }

static void name_in(struct rd *r, const struct xn *n, struct obj *o) {
    static const char *const N[] = { "nvSpPr/cNvPr", "nvPicPr/cNvPr", "nvCxnSpPr/cNvPr", "nvGraphicFramePr/cNvPr" };
    for (int i = 0; i < 4; i++) {
        const struct xn *k = xk(n, N[i]);
        if (!k) continue;
        if (xa(k, "name")) snprintf(o->name, sizeof(o->name), "%s", xa(k, "name"));
        if (xa(k, "descr")) snprintf(o->alt, sizeof(o->alt), "%s", xa(k, "descr"));
        const char *u = link_in(r, xk(k, "hlinkClick"));
        if (u && strlen(u) < sizeof(o->link)) strcpy(o->link, u);
        return;
    }
}

static void sp_in(struct rd *r, struct ctx *c, const struct xn *n) {
    const struct xn *sp = xk(n, "spPr"), *ph = ph_of(n), *ln = NULL, *mn = NULL, *tx = xk(n, "txBody");
    struct obj *o = obj_new(OB_BOX);
    o->lw = 0.75f;
    char vert = 0;
    int role = ph ? role_in(ph) : 0;
    const struct master *m = &r->m[c->l ? c->l->m : 0];
    const struct xn *mt = m->x ? xk(m->x->root, "sldMaster/cSld/spTree") : NULL;
    if (ph) {
        if (!strcmp(kind_of(ph), "sldImg") || !strcmp(kind_of(ph), "hdr") ||
            (c->layout && !strcmp(kind_of(ph), "dt"))) {
            obj_free(o);
            return;
        }
        if (!c->layout && c->l) ln = find_ph(xk(c->l->x->root, "sldLayout/cSld/spTree"), ph, false);
        mn = find_ph(mt, ln ? ph_of(ln) : ph, true);
        if (!c->layout && role >= RO_NUM) {
            if (role == RO_NUM) r->d->numbers = true;
            else {
                struct str f = { 0 };
                for (struct xn *q = xk(tx, "p/r"); q; q = xnext(q)) xtext(xk(q, "t"), &f);
                if (f.n && !*r->d->foot) snprintf(r->d->foot, sizeof(r->d->foot), "%s", f.b);
                free(f.b);
            }
            obj_free(o);
            return;
        }
    }
    struct lv L[9];
    memcpy(L, r->def, sizeof(L));
    const struct xn *sty = xk(n, "style");
    if (ph) {
        const struct xn *ts = m->x ? xk(m->x->root, "sldMaster/txStyles") : NULL;
        for (int i = 0; i < 9; i++) {
            L[i] = PLAIN;
            if (r->t) {
                L[i].col = r->t->c[r->map[1]];
                font_in(r, L[i].font, role == RO_TITLE ? "+mj-lt" : "+mn-lt");
            }
        }
        levels_in(r, L, xk(ts, role == RO_TITLE ? "titleStyle" : role && role < RO_NUM ? "bodyStyle" : "otherStyle"));
    }
    const struct xn *chain[3] = { mn, ln, n };
    bool moved = false;
    float px = 0, py = 0, pw = 0, ph_ = 0;
    struct str key = { 0 };
    for (int i = 0; i < 3; i++) {
        const struct xn *k = chain[i];
        if (!k) continue;
        bool has = xfrm_in(xk(k, "spPr/xfrm"), o);
        if (i < 2) {
            px = o->x;
            py = o->y;
            pw = o->w;
            ph_ = o->h;
        } else moved = has;
        body_in(xk(k, "txBody/bodyPr"), o, &vert);
        if (i < 2) {
            levels_in(r, L, xk(k, "txBody/lstStyle"));
            shape_in(r, xk(k, "spPr"), o);
        }
    }
    free(key.b);
    color text = 0;
    style_in(r, sty, o, &text);
    if (text)
        for (int i = 0; i < 9; i++) L[i].col = text;
    levels_in(r, L, xk(tx, "lstStyle"));
    shape_in(r, sp, o);
    if (c->layout) name_in(r, n, o);
    else {
        name_in(r, n, o);
        if (ph) *o->name = 0;
    }
    o->role = role;
    o->idx = role ? CLAMP((int)xnum(ph, "idx", role == RO_TITLE ? 0 : 1), 0, 250) : 0;
    if (ln && role) {
        const struct xn *q = ph_of(ln);
        int lr = role_in(q), li = CLAMP((int)xnum(q, "idx", lr == RO_TITLE ? 0 : 1), 0, 250);
        bool taken = false;
        for (int i = 0; i < c->s->n; i++) taken |= c->s->o[i]->role == lr && c->s->o[i]->idx == li;
        if (!taken && lr) {
            o->role = role = lr;
            o->idx = li;
        }
    }
    if (role && role != RO_PIC && !c->layout)
        o->own = moved && !(same(px, o->x) && same(py, o->y) && same(pw, o->w) && same(ph_, o->h));
    else if (role) o->own = moved && !c->layout;
    const char *geo = xa(xk(sp, "prstGeom"), "prst");
    if (!ph && geo && (!strcmp(geo, "line") || strstr(geo, "Connector"))) {
        o->kind = OB_LINE;
        o->shape = strstr(geo, "bent") ? LN_ELBOW : strstr(geo, "curved") ? LN_CURVE : LN_LINE;
        *o->preset = 0;
        if (o->rot) {
            float p[4], a = o->rot * (float)M_PI / 180, cx = o->x + o->w / 2, cy = o->y + o->h / 2;
            line_ends(o, p);
            for (int i = 0; i < 4; i += 2) {
                float dx = p[i] - cx, dy = p[i + 1] - cy;
                p[i] = cx + dx * cosf(a) - dy * sinf(a);
                p[i + 1] = cy + dx * sinf(a) + dy * cosf(a);
            }
            o->rot = 0;
            line_set(o, p);
        }
        if (!o->line) {
            obj_free(o);
            return;
        }
        obj_add(c->s, o);
        return;
    }
    if (vert && (o->shape == SH_RECT || o->shape == SH_ROUND || o->shape == SH_ELLIPSE || !(o->fill || o->line))) {
        float cx = o->x + o->w / 2, cy = o->y + o->h / 2, w = o->w;
        o->w = o->h;
        o->h = w;
        o->x = cx - o->w / 2;
        o->y = cy - o->h / 2;
        o->rot = fmodf(o->rot + (vert == 2 ? 270 : 90), 360);
        if (role) o->own = true;
    }
    if (o->pic) {
        bool text_ = false;
        for (struct xn *p = xk(tx, "p"); p; p = xnext(p)) text_ |= xk(p, "r") != NULL;
        if (text_) {
            struct obj *b = obj_new(OB_PIC);
            b->x = o->x;
            b->y = o->y;
            b->w = o->w;
            b->h = o->h;
            b->rot = o->rot;
            b->shape = o->shape;
            memcpy(b->adj, o->adj, sizeof(b->adj));
            b->pic = o->pic;
            o->pic = NULL;
            obj_add(c->s, b);
        } else {
            o->kind = OB_PIC;
            o->role = role == RO_PIC ? role : 0;
        }
    }
    if ((!ph || !role) && !o->fill && !o->line && !o->pic) {
        struct str q = { 0 };
        for (struct xn *p = xk(tx, "p"); p; p = xnext(p)) xtext(p, &q);
        bool none = !q.n || strspn(q.b, " \t\r\n") == q.n;
        free(q.b);
        if (none) {
            obj_free(o);
            return;
        }
    }
    color ink = c->layout || !role ? 0 : c->ink;
    o->t = text_in_box(r, c->layout && role ? NULL : tx, L, ink, role == RO_BODY || role == RO_SUB || role == RO_PIC);
    if (role == RO_PIC && !o->t->p[0]->n) o->fit = FIT_NONE;
    obj_add(c->s, o);
}

static void pic_in(struct rd *r, struct ctx *c, const struct xn *n) {
    const struct xn *bf = xk(n, "blipFill"), *sp = xk(n, "spPr"), *ph = ph_of(n), *nv = xk(n, "nvPicPr/nvPr");
    struct obj *o = obj_new(OB_PIC);
    o->lw = 0.75f;
    if (xk(nv, "videoFile") || xk(nv, "audioFile") || xk(nv, "wavAudioFile")) r->d->lost |= PL_VIDEO;
    if (ph && c->l && !c->layout) {
        const struct xn *ln = find_ph(xk(c->l->x->root, "sldLayout/cSld/spTree"), ph, false);
        if (ln) {
            shape_in(r, xk(ln, "spPr"), o);
            o->fill = o->fill2 = 0;
            xfrm_in(xk(ln, "spPr/xfrm"), o);
            o->role = role_in(ph);
            o->idx = CLAMP((int)xnum(ph, "idx", 1), 0, 250);
            if (o->role >= RO_NUM || o->role == RO_TITLE) o->role = 0;
        }
    }
    float px = o->x, py = o->y, pw = o->w, h0 = o->h;
    color text = 0;
    style_in(r, xk(n, "style"), o, &text);
    bool moved = xfrm_in(xk(sp, "xfrm"), o);
    shape_in(r, sp, o);
    o->fill = o->fill2 = 0;
    if (o->role) o->own = moved && !(same(px, o->x) && same(py, o->y) && same(pw, o->w) && same(h0, o->h));
    name_in(r, n, o);
    if (!o->pic) o->pic = pic_of(r, xa(xk(bf, "blip"), "r:embed"));
    if (!o->pic) {
        r->d->lost |= PL_DRAWINGS;
        obj_free(o);
        return;
    }
    const struct xn *q = xk(bf, "srcRect");
    static const char *const N[] = { "l", "t", "r", "b" };
    float e[4];
    for (int i = 0; i < 4; i++) e[i] = clampf(frac(q, N[i], 0), -20, 0.98f);
    for (int k = 0; k < 2; k++) {
        float all = 1 - e[k] - e[k + 2];
        if (all <= 0.01f) {
            e[k] = e[k + 2] = 0;
            continue;
        }
        float a = MIN(e[k], 0), b = MIN(e[k + 2], 0), *pos = k ? &o->y : &o->x, *len = k ? &o->h : &o->w;
        *pos += *len * -a / all;
        *len *= (all + a + b) / all;
        if (a || b) o->own = o->role;
        e[k] = MAX(e[k], 0);
        e[k + 2] = MAX(e[k + 2], 0);
    }
    memcpy(o->crop, e, sizeof(e));
    const struct xn *am = xk(bf, "blip/alphaModFix");
    if (am) o->op = clampf(frac(am, "amt", 1), 0, 1);
    if (o->shape != SH_ROUND && o->shape != SH_ELLIPSE) {
        o->shape = SH_RECT;
        path_free(o->path);
        o->path = NULL;
    }
    *o->preset = 0;
    obj_add(c->s, o);
}

// from the measures of the group to those outside
static void inside_group(struct obj *o, const struct obj *g, const float *ch) {
    float sx = ch[2] > 0 ? g->w / ch[2] : 1, sy = ch[3] > 0 ? g->h / ch[3] : 1, gx = g->x + g->w / 2,
          gy = g->y + g->h / 2, a = g->rot * (float)M_PI / 180, co = cosf(a), si = sinf(a);
    bool line_ = o->kind == OB_LINE;
    float p[4];
    if (line_) line_ends(o, p);
    else {
        p[0] = o->x + o->w / 2;
        p[1] = o->y + o->h / 2;
    }
    for (int i = 0; i < (line_ ? 4 : 2); i += 2) {
        float x = g->x + (p[i] - ch[0]) * sx, y = g->y + (p[i + 1] - ch[1]) * sy;
        if (g->mx) x = 2 * gx - x;
        if (g->my) y = 2 * gy - y;
        p[i] = gx + (x - gx) * co - (y - gy) * si;
        p[i + 1] = gy + (x - gx) * si + (y - gy) * co;
    }
    for (int i = 0; i < (line_ ? 4 : 2); i++) p[i] = clampf(p[i], -30000, 30000);
    if (line_) {
        line_set(o, p);
        return;
    }
    bool side = (o->rot > 45 && o->rot < 135) || (o->rot > 225 && o->rot < 315);
    float w = clampf(o->w * (side ? sy : sx), 0, 30000), h = clampf(o->h * (side ? sx : sy), 0, 30000);
    if (w != o->w || h != o->h) obj_size(o, w, h);
    o->x = p[0] - o->w / 2;
    o->y = p[1] - o->h / 2;
    if (g->mx) {
        o->mx ^= 1;
        o->rot = -o->rot;
    }
    if (g->my) {
        o->my ^= 1;
        o->rot = -o->rot;
    }
    o->rot = fmodf(o->rot + g->rot + 720, 360);
}

static void tree_in(struct rd *r, struct ctx *c, const struct xn *tree, bool places, bool others) {
    if (!tree || r->depth > 20) return;
    r->depth++;
    for (const struct xn *k = tree->kid; k; k = k->next) {
        const char *n = k->name;
        if (!n || c->s->n > 4000) continue;
        if (!strcmp(n, "AlternateContent")) {
            const struct xn *f = xk(k, "Fallback");
            tree_in(r, c,
                f && (xk(f, "sp") || xk(f, "pic") || xk(f, "grpSp") || xk(f, "graphicFrame") || xk(f, "cxnSp"))
                    ? f
                    : xk(k, "Choice"),
                places, others);
            continue;
        }
        const struct xn *hid = xk(k, "nvSpPr/cNvPr");
        if (!hid) hid = xk(k, "nvPicPr/cNvPr");
        if (!hid) hid = xk(k, "nvGrpSpPr/cNvPr");
        if (hid && yes(xa(hid, "hidden"))) continue;
        if (ph_of(k) ? !places : !others) continue;
        if (!strcmp(n, "sp") || !strcmp(n, "cxnSp")) sp_in(r, c, k);
        else if (!strcmp(n, "pic")) pic_in(r, c, k);
        else if (!strcmp(n, "graphicFrame")) frame_in(r, c, k);
        else if (!strcmp(n, "contentPart")) r->d->lost |= PL_DRAWINGS;
        else if (!strcmp(n, "grpSp")) {
            const struct xn *x = xk(k, "grpSpPr/xfrm");
            struct obj g = { .rot = 0 };
            bool has = xfrm_in(x, &g);
            float ch[4] = { pt(xnum(xk(x, "chOff"), "x", 0)), pt(xnum(xk(x, "chOff"), "y", 0)),
                pt(xnum(xk(x, "chExt"), "cx", 0)), pt(xnum(xk(x, "chExt"), "cy", 0)) };
            int from = c->s->n;
            color was = r->gfill;
            struct fl f = fill_in(r, xk(k, "grpSpPr"));
            pict_free(f.pic);
            if (f.set) r->gfill = f.a;
            tree_in(r, c, k, places, others);
            r->gfill = was;
            if (has)
                for (int i = from; i < c->s->n; i++) inside_group(c->s->o[i], &g, ch);
            if (r->depth == 1 && c->s->n > from + 1) {
                r->d->grps++;
                for (int i = from; i < c->s->n; i++) c->s->o[i]->grp = r->d->grps;
            }
        }
    }
    r->depth--;
}

// Tables take their colours from a style that is named by a number. PowerPoint knows some styles by heart, so files may
// leave them out.
struct tst {
    color whole, band, head, side, ink, headink, grid;
    bool bold, lines;
};

static struct tst table_style(struct rd *r, const char *id) {
    struct tst s = { 0 };
    const struct xn *k = NULL;
    if (!r->t || !id) return s;
    for (k = r->tstyles ? xk(r->tstyles->root, "tblStyleLst/tblStyle") : NULL; k; k = xnext(k))
        if (xa(k, "styleId") && !strcasecmp(xa(k, "styleId"), id)) break;
    if (k) {
        s.whole = col_of(r, xk(k, "wholeTbl/tcStyle/fill/solidFill"), 0);
        s.band = col_of(r, xk(k, "band1H/tcStyle/fill/solidFill"), s.whole);
        s.head = col_of(r, xk(k, "firstRow/tcStyle/fill/solidFill"), s.whole);
        s.side = col_of(r, xk(k, "firstCol/tcStyle/fill/solidFill"), 0);
        s.ink = col_of(r, xk(k, "wholeTbl/tcTxStyle"), 0);
        s.headink = col_of(r, xk(k, "firstRow/tcTxStyle"), s.ink);
        s.bold = yes(xa(xk(k, "firstRow/tcTxStyle"), "b"));
        const struct xn *l = xk(k, "wholeTbl/tcStyle/tcBdr/insideH/ln/solidFill");
        if (!l) l = xk(k, "wholeTbl/tcStyle/tcBdr/insideV/ln/solidFill");
        s.lines = l != NULL;
        s.grid = col_of(r, l, 0);
        return s;
    }
    static const char *const M[] = { "{073A0DAA-6AF3-43AB-8588-CEC1D06C72B9}", "{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}",
        "{21E4AEA4-8DFA-4A89-87EB-49C32662AFE0}", "{F5AB1C69-6EDB-4FF4-983F-18BD219EF322}",
        "{00A15C55-8517-42AA-B614-E9B94910E393}", "{7DF18680-E054-41AD-8BC1-D1AEF772440D}",
        "{93296810-A885-4BE3-A3E7-6D5BEEA58F35}" };
    if (!strcasecmp(id, "{2D5ABB26-0587-4C30-8999-92F81FD0307C}")) return s;
    if (!strcasecmp(id, "{5940675A-B579-460E-94D1-54222C63F5DA}")) {
        s.lines = true;
        return s;
    }
    int a = 1;
    for (int i = 0; i < LEN(M); i++)
        if (!strcasecmp(id, M[i])) a = i;
    color c = a ? r->t->c[3 + a] : r->t->c[0], paper = r->t->c[r->map[0]];
    s.whole = mix(paper, c, 0.1f);
    s.band = mix(paper, c, 0.22f);
    s.head = c;
    s.headink = s.grid = r->t->c[1];
    s.bold = s.lines = true;
    return s;
}

static void table_in(struct rd *r, struct ctx *c, const struct xn *t, struct obj *o) {
    const struct xn *tp = xk(t, "tblPr");
    struct str id = { 0 };
    xtext(xk(tp, "tableStyleId"), &id);
    struct tst s = table_style(r, id.b);
    free(id.b);
    bool head = yes(xa(tp, "firstRow")), band = yes(xa(tp, "bandRow")), side = yes(xa(tp, "firstCol"));
    struct lv L[9];
    memcpy(L, r->def, sizeof(L));
    if (s.ink)
        for (int i = 0; i < 9; i++) L[i].col = s.ink;
    struct rdoc *d = o->t = box_text(L[0].font, L[0].size, 0, 0, A_LEFT, 0, 1);
    d->ink = L[0].col;
    d->lcol = r->t ? r->t->c[10] : 0;
    d->only_table = true;
    rp_free(d->p[0]);
    d->np = 0;
    struct rtable *g = rd_table(d, 0);
    g->ncol = 0;
    g->pad = 3.6f;
    g->side = 7.2f;
    g->minh = 0;
    g->lines = s.lines;
    g->grid = s.grid;
    u32 tid = g->id;
    float sum = 0, high = 0;
    for (struct xn *k = xk(t, "tblGrid/gridCol"); k; k = xnext(k)) {
        if (g->ncol >= 32) {
            r->d->lost |= PL_DRAWINGS;
            break;
        }
        float w = clampf(pt(xnum(k, "w", 0)), 4, 4000);
        g->w[g->ncol++] = w;
        sum += w;
    }
    if (!g->ncol) {
        g->w[g->ncol++] = MAX(o->w, 40);
        sum = g->w[0];
    }
    int row = 0, tops = 0;
    for (struct xn *tr = xk(t, "tr"); tr && row < 1000; tr = xnext(tr), row++) {
        float h = clampf(pt(xnum(tr, "h", 0)), 1, 4000);
        high += h;
        int col = 0;
        for (struct xn *tc = xk(tr, "tc"); tc && col < g->ncol; tc = xnext(tc), col++) {
            if (yes(xa(tc, "hMerge"))) continue;
            const struct xn *cp = xk(tc, "tcPr");
            struct pattr a = { .tbl = tid,
                .row = row,
                .col = col,
                .span = CLAMP((int)xnum(tc, "gridSpan", 1), 1, g->ncol - col),
                .vjoin = yes(xa(tc, "vMerge")),
                .head = head && !row,
                .before = h };
            bool top = head && !row, first = side && !col;
            a.shade = top ? s.head : first && s.side ? s.side : band && ((row - head) & 1) == 0 ? s.band : s.whole;
            struct fl f = fill_in(r, cp);
            pict_free(f.pic);
            if (f.set) a.shade = f.a;
            if (a.vjoin)  // a part of the cell above
                for (int i = d->np - 1; i >= 0 && d->p[i]->a.row >= row - 1; i--)
                    if (d->p[i]->a.row == row - 1 && d->p[i]->a.col == col) {
                        a.shade = d->p[i]->a.shade;
                        break;
                    }
            if (!row && !col && xa(cp, "marT")) g->pad = clampf(pt(xnum(cp, "marT", 0)), 0, 40);
            if (!row && !col && xa(cp, "marL")) g->side = clampf(pt(xnum(cp, "marL", 0)), 0, 60);
            const char *va = xa(cp, "anchor");
            a.va = !va ? VC_TOP : *va == 'c' ? VC_MIDDLE : *va == 'b' ? VC_BOTTOM : VC_TOP;
            tops += !a.vjoin && !a.va;
            static const char *const E[] = { "lnB", "lnR", "lnL", "lnT" };
            struct fl e = { 0 };
            for (int i = 0; i < 4 && !e.set; i++)
                if (xk(cp, E[i])) e = fill_in(r, xk(cp, E[i])), pict_free(e.pic);
            if (e.set && e.a) g->lines = true, g->grid = e.a;
            else if (e.set && !row && !col) g->lines = false;
            struct lv C[9];
            memcpy(C, L, sizeof(C));
            if (top || first)
                for (int i = 0; i < 9; i++) {
                    if (top && s.headink) C[i].col = s.headink;
                    if (s.bold) C[i].fl |= C_BOLD;
                }
            int was = d->np;
            const struct xn *tx = xk(tc, "txBody");
            levels_in(r, C, xk(tx, "lstStyle"));
            for (struct xn *p = xk(tx, "p"); p && r->left > 0; p = xnext(p)) para_in(r, d, p, C, &a);
            if (d->np == was) {
                struct para *p = rp_new(d, 0);
                p->a = a;
                rd_push(d, p);
            }
            for (int i = was + 1; i < d->np; i++) d->p[i]->a.before = 0;
            g = rd_table(d, tid);
        }
    }
    if (!d->np) {
        struct para *p = rp_new(d, 0);
        p->a.tbl = tid;
        p->a.span = 1;
        rd_push(d, p);
    }
    g->top = tops > 0;
    for (int i = 0; i < d->np && !tops; i++)
        if (d->p[i]->a.va == VC_MIDDLE) d->p[i]->a.va = 0;
    rd_ready(d);
    o->kind = OB_TABLE;
    o->ml = o->mr = o->mt = o->mb = 0;
    o->w = d->pw = sum;
    d->stale = true;
    rd_layout(d);
    o->h = d->height;
    (void)high;
    (void)c;
}

static void frame_in(struct rd *r, struct ctx *c, const struct xn *n) {
    const struct xn *g = xk(n, "graphic/graphicData"), *ph = ph_of(n), *k;
    struct obj *o = obj_new(OB_BOX);
    xfrm_in(xk(n, "xfrm"), o);
    name_in(r, n, o);
    bool ok = false;
    if ((k = xk(g, "tbl"))) {
        table_in(r, c, k, o);
        ok = true;
    } else if ((k = xk(g, "chart")) && !strstr(xa(g, "uri") ? xa(g, "uri") : "", "chartex")) {
        const char *p = rel_of(r->rels, xa(k, "r:id"), r->dir);
        size_t len = 0;
        char *x = p ? zip_get(r->z, p, &len) : NULL;
        if (x) {
            o->bk = bk_new();
            o->ch = chart_read(x, len, o->bk);
            free(x);
            if (o->ch) {
                o->kind = OB_CHART;
                bk_ready(o->bk);
                if (o->ch->ink == c->ink) o->ch->ink = 0;
                if (!o->ch->own[0] && r->t) {
                    for (int i = 0; i < 6; i++) o->ch->own[i] = r->t->c[4 + i];
                    o->ch->own[6] = mix(r->t->c[4], RGB(0), 0.4f);
                    o->ch->own[7] = mix(r->t->c[5], RGB(0), 0.4f);
                }
                ok = true;
            }
        }
        if (!ok) r->d->lost |= PL_CHARTS;
    } else if ((k = xk(g, "relIds"))) {  // a diagram: the file also contains how it looks
        const char *p = rel_of(r->rels, xa(k, "r:dm"), r->dir);
        struct xml *x = p ? zip_xml(r->z, p) : NULL;
        const char *id = NULL;
        for (const struct xn *e = x ? xk(x->root, "dataModel/extLst/ext") : NULL; e && !id; e = xnext(e))
            id = xa(xk(e, "dataModelExt"), "relId");
        p = id ? rel_of(r->rels, id, r->dir) : NULL;
        char part[200];
        snprintf(part, sizeof(part), "%s", p ? p : "");
        struct xml *q = p ? zip_xml(r->z, part) : NULL;
        const struct xn *t = q ? xk(q->root, "drawing/spTree") : NULL;
        if (t) {
            struct xml *rels = rels_for(r->z, part);
            const struct xml *was = r->rels;
            char dir[200];
            strcpy(dir, r->dir);
            part_open(r, part, rels, NULL);
            int from = c->s->n;
            struct ctx in = *c;
            in.l = NULL;
            tree_in(r, &in, t, true, true);
            r->rels = was;
            strcpy(r->dir, dir);
            xml_free(rels);
            struct obj f = *o;
            float ch[4] = { 0, 0, o->w, o->h };
            for (int i = from; i < c->s->n; i++) inside_group(c->s->o[i], &f, ch);
            if (c->s->n > from + 1) {
                r->d->grps++;
                for (int i = from; i < c->s->n; i++) c->s->o[i]->grp = r->d->grps;
            }
        } else r->d->lost |= PL_DRAWINGS;
        xml_free(x);
        xml_free(q);
    } else {
        for (const struct xn *a = g ? g->kid : NULL; a && !ok; a = a->next) {
            if (!a->name) continue;
            const struct xn *b = xk(a, "Fallback/oleObj/pic");
            if (!b) b = xk(a, "pic");
            if (b) {
                int from = c->s->n;
                pic_in(r, c, b);
                if (c->s->n > from) {
                    struct obj *q = c->s->o[from];
                    q->x = o->x;
                    q->y = o->y;
                    q->w = o->w;
                    q->h = o->h;
                }
            }
        }
        r->d->lost |= PL_DRAWINGS;
    }
    if (!ok) {
        obj_free(o);
        return;
    }
    if (ph && !c->layout && role_in(ph) == RO_BODY && c->lay) {
        o->role = RO_BODY;
        o->idx = CLAMP((int)xnum(ph, "idx", 1), 0, 250);
        if (!place_of(c->lay, o)) {
            o->role = 0;
            o->idx = 0;
        } else o->own = true;
    }
    obj_add(c->s, o);
}

// ---- reading: masters, layouts, slides ----------------------------------------------------------
static struct bground bg_in(struct rd *r, const struct xn *csld, bool *set) {
    const struct xn *b = xk(csld, "bg"), *p = xk(b, "bgPr"), *q = xk(b, "bgRef");
    struct bground g = { 0 };
    *set = false;
    if (p) {
        struct fl f = fill_in(r, p);
        if (f.set && (f.a || f.pic)) {
            *set = true;
            g = (struct bground){ f.a ? f.a : RGB(0xFFFFFF), f.b, f.dir, f.pic };
        }
    } else if (q) {
        int i = xnum(q, "idx", 0);
        color was = r->ph;
        r->ph = col_of(r, q, r->t ? r->t->c[r->map[0]] : RGB(0xFFFFFF));
        struct fl f = { 0 };
        const struct xn *e =
            r->t ? nth(xk(r->t->fmt, i > 1000 ? "bgFillStyleLst" : "fillStyleLst"), i > 1000 ? i - 1001 : i - 1) : NULL;
        if (e && strcmp(e->name, "blipFill") && fill_one(r, e, &f) && f.a)
            g = (struct bground){ f.a, f.b, f.dir, NULL };
        else g.a = r->ph;
        *set = true;
        r->ph = was;
    }
    g.a |= 0xFF000000;
    if (g.b) g.b |= 0xFF000000;
    return g;
}

static void theme_in(struct rd *r, struct thm *t, const char *part) {
    static const u32 D[] = { 0, 0xFFFFFF, 0x44546A, 0xE7E6E6, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5,
        0x70AD47, 0x0563C1, 0x954F72 };
    for (int i = 0; i < 12; i++) t->c[i] = RGB(D[i]);
    strcpy(t->head, "Inter");
    strcpy(t->body, "Inter");
    t->x = part ? zip_xml(r->z, part) : NULL;
    const struct xn *e = t->x ? xk(t->x->root, "theme/themeElements") : NULL;
    static const u8 id[12] = { 1, 0, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11 };
    r->map = id;
    for (int i = 0; i < 12; i++) t->c[i] = col_of(r, xk(xk(e, "clrScheme"), SLOT[i]), t->c[i]) | 0xFF000000;
    const char *f = xa(xk(e, "fontScheme/majorFont/latin"), "typeface"),
               *b = xa(xk(e, "fontScheme/minorFont/latin"), "typeface");
    if (b && *b) snprintf(t->body, 48, "%s", b);
    if (f && *f) snprintf(t->head, 48, "%s", f);
    t->fmt = xk(e, "fmtScheme");
}

static const char *first_rel(const struct xml *rels, const char *type, const char *dir) {
    for (struct xn *q = rels ? xk(rels->root, "Relationships/Relationship") : NULL; q; q = xnext(q)) {
        const char *t = xa(q, "Type"), *g = xa(q, "Target");
        int l = strlen(type);
        if (t && g && (int)strlen(t) > l && !strcmp(t + strlen(t) - l, type) && t[strlen(t) - l - 1] == '/')
            return rel_path(dir, g);
    }
    return NULL;
}

static int master_in(struct rd *r, const char *part) {
    for (int i = 0; i < r->nm; i++)
        if (!strcmp(r->m[i].part, part)) return i;
    if (r->nm >= LEN(r->m)) return 0;
    struct master *m = &r->m[r->nm];
    snprintf(m->part, sizeof(m->part), "%s", part);
    m->x = zip_xml(r->z, m->part);
    if (!m->x || !xk(m->x->root, "sldMaster")) {
        xml_free(m->x);
        m->x = NULL;
        return -1;
    }
    m->rels = rels_for(r->z, m->part);
    char th[200];
    const char *t = first_rel(m->rels, "theme", "ppt/slideMasters");
    snprintf(th, sizeof(th), "%s", t ? t : "");
    theme_in(r, &m->t, t ? th : NULL);
    static const char *const N[] = { "bg1", "tx1", "bg2", "tx2", "accent1", "accent2", "accent3", "accent4", "accent5",
        "accent6", "hlink", "folHlink" };
    const struct xn *q = xk(m->x->root, "sldMaster/clrMap");
    for (int i = 0; i < 12; i++) {
        m->map[i] = i == 0 ? 1 : i == 1 ? 0 : i == 2 ? 3 : i == 3 ? 2 : i;
        const char *v = xa(q, N[i]);
        for (int k = 0; v && k < 12; k++)
            if (!strcmp(v, SLOT[k])) m->map[i] = k;
    }
    return r->nm++;
}

// the number of the layout; it is read when it is needed for the first time
static int lay_in(struct rd *r, const char *part, bool plain) {
    for (int i = 0; i < r->nl; i++)
        if (r->l[i].plain == plain && !strcmp(r->l[i].part, part)) return i;
    if (r->nl >= 200) return 0;
    struct lay l = { .plain = plain };
    snprintf(l.part, sizeof(l.part), "%s", part);
    l.x = zip_xml(r->z, l.part);
    if (!l.x || !xk(l.x->root, "sldLayout")) {
        xml_free(l.x);
        return -1;
    }
    l.rels = rels_for(r->z, l.part);
    const char *mp = first_rel(l.rels, "slideMaster", "ppt/slideLayouts");
    l.m = mp ? master_in(r, mp) : r->nm ? 0 : -1;
    if (l.m < 0) {
        xml_free(l.x);
        xml_free(l.rels);
        return -1;
    }
    r->l = realloc(r->l, (r->nl + 1) * sizeof(*r->l));
    r->l[r->nl] = l;
    struct design *z = r->d->dz;
    z->l = realloc(z->l, (z->nl + 1) * sizeof(*z->l));
    struct layout *o = &z->l[z->nl];
    memset(o, 0, sizeof(*o));
    const struct master *m = &r->m[l.m];
    const struct xn *root = xk(l.x->root, "sldLayout"), *cs = xk(root, "cSld");
    snprintf(o->name, sizeof(o->name), "%s%s", xa(cs, "name") ? xa(cs, "name") : "Layout", plain ? " (plain)" : "");
    snprintf(o->type, sizeof(o->type), "%s", xa(root, "type") ? xa(root, "type") : "cust");
    bool set;
    part_open(r, l.part, l.rels, m);
    o->bg = bg_in(r, cs, &set);
    const struct xn *mr = xk(m->x->root, "sldMaster");
    if (!set) {
        part_open(r, m->part, m->rels, m);
        o->bg = bg_in(r, xk(mr, "cSld"), &set);
        if (!set) o->bg = (struct bground){ m->t.c[m->map[0]] };
    }
    struct slide tmp = { 0 };
    struct ctx c = { .s = &tmp, .l = &r->l[r->nl], .layout = true };
    const char *sm = xa(root, "showMasterSp");
    if (!plain && (!sm || yes(sm))) {
        part_open(r, m->part, m->rels, m);
        tree_in(r, &c, xk(mr, "cSld/spTree"), false, true);
    }
    part_open(r, l.part, l.rels, m);
    if (!plain) tree_in(r, &c, xk(cs, "spTree"), false, true);
    int deco = tmp.n;
    tree_in(r, &c, xk(cs, "spTree"), true, false);
    for (int w = RO_NUM; w <= RO_FOOT; w++) {
        bool have = false;
        for (int i = deco; i < tmp.n; i++) have |= tmp.o[i]->role == w;
        for (const struct xn *k = have ? NULL : xk(mr, "cSld/spTree/sp"); k; k = xnext(k))
            if (ph_of(k) && role_in(ph_of(k)) == w) {
                sp_in(r, &c, k);
                break;
            }
    }
    color ink = m->t.c[m->map[1]], title = 0;
    for (int i = 0; i < tmp.n; i++)
        if (tmp.o[i]->role == RO_TITLE && tmp.o[i]->t) title = tmp.o[i]->t->ink;
    float paper = o->bg.pic ? 0.5f : luma(o->bg.b ? mix(o->bg.a, o->bg.b, 0.5f) : o->bg.a);
    if (title && fabsf(luma(ink) - paper) < 0.35f && fabsf(luma(title) - paper) > fabsf(luma(ink) - paper)) ink = title;
    o->ink = ink;
    for (int i = 0; i < tmp.n; i++) {
        struct rdoc *t = tmp.o[i]->t;
        if (!tmp.o[i]->role || !t || t->ink == ink) continue;
        color was = t->ink;
        t->ink = ink;
        for (int p = 0; p < t->np; p++)
            for (int k = 0; k < t->p[p]->nr; k++) {
                struct cattr *a = &t->p[p]->r[k].a;
                a->col = a->col ? own_col(t, a->col) : was;
            }
        struct cattr *a = &t->st[0].c;
        a->col = a->col ? own_col(t, a->col) : was;
    }
    o->o = tmp.o;
    o->n = tmp.n;
    z->nl++;
    return r->nl++;
}

static void slide_in(struct rd *r, int k) {
    const char *part = r->parts[k];
    struct deck *d = r->d;
    struct xml *x = zip_xml(r->z, part), *rels = x ? rels_for(r->z, part) : NULL;
    const struct xn *root = x ? xk(x->root, "sld") : NULL;
    struct slide *s = calloc(1, sizeof(*s));
    s->ref = 1;
    s->uid = r->uid0 + k;
    s->tsec = 0.5f;
    const char *lp = first_rel(rels, "slideLayout", "ppt/slides"), *sm = xa(root, "showMasterSp");
    int l = lp ? lay_in(r, lp, sm && !yes(sm)) : -1;
    if (l < 0) l = 0;
    s->lay = l;
    slide_put(d, d->ns, s);
    if (!root || !r->nl) {
        xml_free(x);
        xml_free(rels);
        return;
    }
    const struct master *m = &r->m[r->l[l].m];
    struct master own = *m;
    part_open(r, part, rels, m);
    const struct xn *ov = xk(root, "clrMapOvr/overrideClrMapping");
    if (ov) {
        static const char *const N[] = { "bg1", "tx1", "bg2", "tx2" };
        for (int i = 0; i < 4; i++) {
            const char *v = xa(ov, N[i]);
            for (int j = 0; v && j < 12; j++)
                if (!strcmp(v, SLOT[j])) own.map[i] = j;
        }
        r->map = own.map;
    }
    s->hidden = xa(root, "show") && !yes(xa(root, "show"));
    s->bg = bg_in(r, xk(root, "cSld"), &s->own_bg);
    if (!s->own_bg) s->bg = (struct bground){ 0 };
    for (int i = 0; i < 9; i++) {
        r->def[i] = PLAIN;
        r->def[i].col = r->t->c[r->map[1]];
        font_in(r, r->def[i].font, "+mn-lt");
    }
    levels_in(r, r->def, xk(r->pres, "defaultTextStyle"));
    struct ctx c = { .s = s, .l = &r->l[l], .lay = &d->dz->l[l] };
    c.ink = ink_of(d, s);
    r->depth = 0;
    tree_in(r, &c, xk(root, "cSld/spTree"), true, true);
    const struct xn *t = xk(root, "transition");
    for (const struct xn *a = xk(root, "AlternateContent"); a && !t; a = xnext(a)) {
        t = xk(a, "Choice/transition");
        if (!t) t = xk(a, "Fallback/transition");
    }
    if (t) {
        const char *sp = xa(t, "spd");
        s->tsec = clampf(xnum(t, "dur", sp && *sp == 's' ? 900 : sp && *sp == 'm' ? 500 : 400) / 1000, 0.1f, 5);
        if (xa(t, "advTm")) s->stay = clampf(xnum(t, "advTm", 0) / 1000, 0, 86400);
        const struct xn *q = nth(t, 0);
        if (q && strcmp(q->name, "sndAc") && strcmp(q->name, "extLst")) {
            static const struct {
                const char *n;
                u8 k;
            } T[] = { { "push", TR_PUSH }, { "cover", TR_PUSH }, { "pull", TR_PUSH }, { "pan", TR_PUSH },
                { "wipe", TR_WIPE }, { "split", TR_WIPE }, { "blinds", TR_WIPE }, { "strips", TR_WIPE },
                { "reveal", TR_WIPE }, { "zoom", TR_ZOOM }, { "warp", TR_ZOOM }, { "flythrough", TR_ZOOM } };
            s->trans = TR_FADE;
            for (int i = 0; i < LEN(T); i++)
                if (!strcmp(q->name, T[i].n)) s->trans = T[i].k;
        }
    }
    if (xk(root, "timing/tnLst/par/cTn/childTnLst/seq")) d->lost |= PL_ANIM;
    if (first_rel(rels, "comments", "ppt/slides")) d->lost |= PL_COMMENTS;
    const char *np = first_rel(rels, "notesSlide", "ppt/slides");
    char nb[200];
    snprintf(nb, sizeof(nb), "%s", np ? np : "");
    struct xml *nx = np ? zip_xml(r->z, nb) : NULL;
    if (nx) {
        struct xml *nr = rels_for(r->z, nb);
        r->rels = nr;
        for (const struct xn *q = xk(nx->root, "notes/cSld/spTree/sp"); q; q = xnext(q)) {
            const struct xn *ph = ph_of(q);
            if (!ph || strcmp(xa(ph, "type") ? xa(ph, "type") : "body", "body") || !xk(q, "txBody/p") || s->notes)
                continue;
            struct lv L[9];
            for (int i = 0; i < 9; i++) {
                L[i] = PLAIN;
                L[i].size = 13;
                L[i].after = 4;
                L[i].line = 1.2f;
                L[i].col = RGB(0x14171F);
                strcpy(L[i].font, "Inter");
                if (i) L[i].ml = 18 * i;
            }
            struct rdoc *n = text_in_box(r, xk(q, "txBody"), L, 0, false);
            n->ink = 0;
            if (n->np > 1 || n->p[0]->n) s->notes = n;
            else rd_free(n);
        }
        r->rels = NULL;
        xml_free(nr);
        xml_free(nx);
    }
    xml_free(x);
    xml_free(rels);
}

int pptx_load(struct deck *d, struct zipf *z, char *err, int en) {
    struct xml *pr = zip_xml(z, "ppt/presentation.xml"), *rels = zip_xml(z, "ppt/_rels/presentation.xml.rels");
    const struct xn *root = pr ? xk(pr->root, "presentation") : NULL;
    if (!root) {
        snprintf(err, en, zip_name(z, 0) ? "There is no presentation in this file." : "The file is damaged.");
        xml_free(pr);
        xml_free(rels);
        return -1;
    }
    struct rd *r = calloc(1, sizeof(*r));
    r->z = z;
    r->d = d;
    r->pres = root;
    r->left = 8 << 20;
    while (d->ns) slide_drop(d, d->ns - 1);
    design_free(d->dz);
    struct design *dz = d->dz = calloc(1, sizeof(*dz));
    dz->ref = 1;
    const struct xn *sz = xk(root, "sldSz");
    d->w = clampf(xnum(sz, "cx", 9144000) / EMU, 72, 4032);
    d->h = clampf(xnum(sz, "cy", 6858000) / EMU, 72, 4032);
    r->tstyles = zip_xml(z, "ppt/tableStyles.xml");
    for (const struct xn *m = xk(root, "sldMasterIdLst/sldMasterId"); m; m = xnext(m)) {
        const char *p = rel_of(rels, xa(m, "r:id"), "ppt");
        int k = p ? master_in(r, p) : -1;
        if (k < 0) continue;
        for (const struct xn *l = xk(r->m[k].x->root, "sldMaster/sldLayoutIdLst/sldLayoutId"); l && r->nl < 60;
            l = xnext(l)) {
            const char *q = rel_of(r->m[k].rels, xa(l, "r:id"), "ppt/slideMasters");
            if (q) lay_in(r, q, false);
        }
    }
    int cap = 0;
    for (const struct xn *s = xk(root, "sldIdLst/sldId"); s && r->ns < 3000; s = xnext(s)) {
        const char *p = rel_of(rels, xa(s, "r:id"), "ppt");
        if (!p || strlen(p) > 190) continue;
        if (r->ns == cap) r->parts = realloc(r->parts, (cap += 64) * 200);
        strcpy(r->parts[r->ns++], p);
    }
    for (int i = 0; i < r->ns; i++) {
        u32 u = new_uid();
        if (!i) r->uid0 = u;
    }
    if (r->nm) {
        const struct thm *t = &r->m[0].t;
        const u8 *m = r->m[0].map;
        dz->bg = t->c[m[0]];
        dz->ink = t->c[m[1]];
        dz->bg2 = t->c[m[2]];
        dz->ink2 = t->c[m[3]];
        for (int i = 0; i < 6; i++) dz->ac[i] = t->c[4 + i];
        dz->link = t->c[10];
        strcpy(dz->head, t->head);
        strcpy(dz->body, t->body);
        const char *n = t->x ? xa(xk(t->x->root, "theme"), "name") : NULL;
        snprintf(dz->name, sizeof(dz->name), "%s", n && *n ? n : "Design");
        dz->dark = luma(dz->bg) < 0.4f;
    }
    for (int i = 0; i < r->ns && r->nl; i++) slide_in(r, i);
    if (!dz->nl) {
        design_free(d->dz);
        d->dz = design_new(0, d->w, d->h);
        while (d->ns) slide_drop(d, d->ns - 1);
    }
    if (!d->ns) slide_put(d, 0, slide_new(d, 0));
    struct xml *co = zip_xml(z, "docProps/core.xml");
    if (co) {
        struct str t = { 0 };
        xtext(xk(co->root, "coreProperties/title"), &t);
        snprintf(d->title, sizeof(d->title), "%s", t.b ? t.b : "");
        t.n = 0;
        if (t.b) *t.b = 0;
        xtext(xk(co->root, "coreProperties/creator"), &t);
        snprintf(d->author, sizeof(d->author), "%s", t.b ? t.b : "");
        free(t.b);
    }
    xml_free(co);
    bool bad = r->ns && !r->nl;
    for (int i = 0; i < r->nm; i++) {
        xml_free(r->m[i].x);
        xml_free(r->m[i].rels);
        xml_free(r->m[i].t.x);
    }
    for (int i = 0; i < r->nl; i++) {
        xml_free(r->l[i].x);
        xml_free(r->l[i].rels);
    }
    for (int i = 0; i < r->npic; i++) pict_free(r->pic[i].p);
    free(r->pic);
    free(r->l);
    free(r->parts);
    xml_free(r->tstyles);
    free(r);
    xml_free(pr);
    xml_free(rels);
    if (bad) {
        snprintf(err, en, "The file is damaged.");
        return -1;
    }
    deck_ready(d);
    return 0;
}

int deck_load(struct deck *d, const char *path, char *err, int en) {
    size_t n;
    char *b = read_file(path, &n);
    if (!b) {
        snprintf(err, en, "%s", strerror(errno));
        return -1;
    }
    int k = -1;
    if (n > 4 && !memcmp(b, "PK\3\4", 4)) {
        struct zipf *z = zip_open(b, n);
        if (!z) snprintf(err, en, "The file is damaged.");
        else {
            char *m = zip_get(z, "content.xml", NULL);
            k = m ? odp_load(d, z, err, en) : pptx_load(d, z, err, en);
            free(m);
            zip_close(z);
        }
    } else if (n > 8 && !memcmp(b, "\xD0\xCF\x11\xE0", 4)) k = ppt97_load(d, (const u8 *)b, n, err, en);
    else snprintf(err, en, "This is not a presentation that Slides can read.");
    free(b);
    return k;
}
