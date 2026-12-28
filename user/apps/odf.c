// SPDX-License-Identifier: GPL-3.0-or-later
// Writes OpenDocument files: the package, styles, and text documents (odt). Tables are in odsout.c, slides in odp.c.
#include "odf.h"
#include "sheet.h"

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"

void odf_head(struct str *s, const char *root) {
    static const char *const N[][2] = { { "office", "office" }, { "style", "style" }, { "text", "text" },
        { "table", "table" }, { "draw", "drawing" }, { "number", "datastyle" }, { "chart", "chart" },
        { "presentation", "presentation" }, { "meta", "meta" }, { "config", "config" }, { "dr3d", "dr3d" },
        { "form", "form" }, { "script", "script" } };
    putf(s, HEAD "<office:%s", root);
    for (int i = 0; i < LEN(N); i++)
        putf(s, " xmlns:%s=\"urn:oasis:names:tc:opendocument:xmlns:%s:1.0\"", N[i][0], N[i][1]);
    put(s,
        " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
        " xmlns:smil=\"urn:oasis:names:tc:opendocument:xmlns:smil-compatible:1.0\" xmlns:anim=\"urn:oasis:names:tc:opendocument:xmlns:animation:1.0\""
        " xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\""
        " xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\""
        " xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\" xmlns:drawooo=\"http://openoffice.org/2010/draw\""
        " xmlns:dom=\"http://www.w3.org/2001/xml-events\" office:version=\"1.3\">",
        -1);
}

void odf_file(struct odf *o, const char *name, const char *type, const void *b, size_t n, bool pack) {
    zip_put(o->z, name, b, n, pack);
    putf(&o->man, "<manifest:file-entry manifest:full-path=\"%s\" manifest:media-type=\"%s\"/>", name, type);
}

void odf_xml(struct odf *o, const char *name, struct str *s) {
    odf_file(o, name, "text/xml", s->b, s->n, true);
    free(s->b);
    *s = (struct str){ 0 };
}

void odf_open(struct odf *o, const char *type) {
    memset(o, 0, sizeof(*o));
    o->z = zip_new();
    zip_put(o->z, "mimetype", type, strlen(type), false);  // first and as it is, so that others see what it is
    putf(&o->man,
        HEAD
        "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
        "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"%s\"/>",
        type);
    put(&o->body, "", 0);
    put(&o->sty, "", 0);
    put(&o->fonts, "", 0);
    put(&o->master, "", 0);
}

int odf_save(struct odf *o, const char *path) {
    put(&o->man, "</manifest:manifest>", -1);
    zip_put(o->z, "META-INF/manifest.xml", o->man.b, o->man.n, true);
    for (int i = 0; i < o->nkey; i++) free(o->key[i]);
    free(o->key);
    free(o->num);
    free(o->man.b);
    free(o->body.b);
    free(o->sty.b);
    free(o->fonts.b);
    free(o->master.b);
    return zip_write(o->z, path);
}

static u32 hash(const char *s) {
    u32 h = 2166136261u;
    while (*s) h = (h ^ (u8)*s++) * 16777619u;
    return h;
}

// the name of an automatic style; false: it is new, and the caller has to write it down
static bool named(struct odf *o, const char *prefix, struct str *k, char **out) {
    static char names[8][24];
    static int at;
    char *name = *out = names[at = (at + 1) & 7];
    // an open hash table: num[] holds the place in key[] + 1
    static __thread int *tab;
    static __thread int ntab;
    static __thread struct odf *who;
    if (who != o || !o->nkey) {
        free(tab);
        tab = calloc(ntab = 256, sizeof(*tab));
        who = o;
        for (int i = 0; i < o->nkey; i++) {
            u32 h = hash(o->key[i]) & (ntab - 1);
            while (tab[h]) h = (h + 1) & (ntab - 1);
            tab[h] = i + 1;
        }
    }
    u32 h = hash(k->b) & (ntab - 1);
    while (tab[h] && strcmp(o->key[tab[h] - 1], k->b)) h = (h + 1) & (ntab - 1);
    if (tab[h]) {
        snprintf(name, 24, "%s%d", prefix, o->num[tab[h] - 1]);
        free(k->b);
        return true;
    }
    if (o->nkey == o->ckey) {
        o->ckey = o->ckey * 2 + 64;
        o->key = realloc(o->key, o->ckey * sizeof(*o->key));
        o->num = realloc(o->num, o->ckey * sizeof(*o->num));
    }
    o->key[o->nkey] = k->b;
    o->num[o->nkey++] = ++o->count;
    tab[h] = o->nkey;
    if (o->nkey * 2 > ntab) {
        ntab *= 2;
        free(tab);
        tab = calloc(ntab, sizeof(*tab));
        for (int i = 0; i < o->nkey; i++) {
            u32 q = hash(o->key[i]) & (ntab - 1);
            while (tab[q]) q = (q + 1) & (ntab - 1);
            tab[q] = i + 1;
        }
    }
    snprintf(name, 24, "%s%d", prefix, o->count);
    return false;
}

const char *odf_style(
    struct odf *o, const char *prefix, const char *family, const char *parent, const char *inner, const char *more) {
    struct str k = { 0 };
    char *name;
    putf(&k, "%d%s %s %s %s|%s", o->in_master, prefix, family, parent ? parent : "", more ? more : "", inner);
    if (named(o, prefix, &k, &name)) return name;
    struct str *s = o->in_master ? &o->master : &o->sty;
    putf(s, "<style:style style:name=\"%s\" style:family=\"%s\"", name, family);
    if (parent) putf(s, " style:parent-style-name=\"%s\"", parent);
    if (more) putf(s, " %s", more);
    if (*inner) {
        put(s, ">", 1);
        put(s, inner, -1);
        put(s, "</style:style>", -1);
    } else put(s, "/>", 2);
    return name;
}

const char *odf_list(struct odf *o, const char *inner) {
    struct str k = { 0 };
    char *name;
    putf(&k, "%dlist %s", o->in_master, inner);
    if (named(o, "Li", &k, &name)) return name;
    struct str *s = o->in_master ? &o->master : &o->sty;
    putf(s, "<text:list-style style:name=\"%s\">", name);
    put(s, inner, -1);
    put(s, "</text:list-style>", -1);
    return name;
}

const char *odf_font(struct odf *o, const char *name) {
    for (int i = 0; i < o->nfont; i++)
        if (!strcmp(o->font[i], name)) return o->font[i];
    int f = rd_family(name);
    struct str n = { 0 };
    xsafe(&n, name, -1);
    putf(&o->fonts,
        "<style:font-face style:name=\"%s\" svg:font-family=\"%s%s%s\" style:font-family-generic=\"%s\" style:font-pitch=\"%s\"/>",
        n.b, strchr(name, ' ') ? "&apos;" : "", n.b, strchr(name, ' ') ? "&apos;" : "",
        f == 1       ? "roman"
            : f == 2 ? "modern"
                     : "swiss",
        f == 2 ? "fixed" : "variable");
    free(n.b);
    int i = MIN(o->nfont, LEN(o->font) - 1);
    snprintf(o->font[i], sizeof(o->font[i]), "%s", name);
    if (o->nfont < LEN(o->font)) o->nfont++;
    return o->font[i];
}

const char *odf_pic(struct odf *o, const u8 *data, size_t n, const char *ext) {
    static char name[64];
    int i = 0;
    while (i < o->npic && i < LEN(o->pic) && o->pic[i] != data) i++;
    const char *e = !strcmp(ext, "jpeg") ? "jpg" : ext;
    snprintf(name, sizeof(name), "Pictures/%d.%s", i + 1, e);
    if (i < o->npic) return name;
    if (o->npic < LEN(o->pic)) o->pic[o->npic++] = data;
    else snprintf(name, sizeof(name), "Pictures/%d.%s", ++o->npic, e);
    odf_file(o, name, !strcmp(e, "jpg") ? "image/jpeg" : sfmt("image/%s", e), data, n, false);
    return name;
}

void odf_meta(struct odf *o, const char *title, const char *author) {
    struct str s = { 0 };
    time_t now = time(NULL);
    struct tm m;
    gmtime_r(&now, &m);
    odf_head(&s, "document-meta");
    put(&s, "<office:meta><meta:generator>Vectra Office</meta:generator><dc:title>", -1);
    xsafe(&s, title, -1);
    put(&s, "</dc:title><meta:initial-creator>", -1);
    xsafe(&s, author, -1);
    put(&s, "</meta:initial-creator><dc:creator>", -1);
    xsafe(&s, author, -1);
    putf(&s, "</dc:creator><dc:date>%04d-%02d-%02dT%02d:%02d:%02dZ</dc:date></office:meta></office:document-meta>",
        m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
    odf_xml(o, "meta.xml", &s);
}

double odf_len(const char *v, double other) {
    if (!v) return other;
    char *e;
    double n = strtod(v, &e);
    if (e == v || !isfinite(n)) return other;
    return !strncmp(e, "cm", 2) ? n * 28.3465
        : !strncmp(e, "mm", 2)  ? n * 2.83465
        : !strncmp(e, "in", 2)  ? n * 72
        : !strncmp(e, "px", 2)  ? n * 0.75
        : !strncmp(e, "pc", 2)  ? n * 12
                                : n;
}

// ---- text ---------------------------------------------------------------------------------------
void odf_span(struct str *o, const char *s, int n) {
    for (int i = 0; i < n;) {
        int e = i;
        while (e < n && s[e] != '\t' && s[e] != '\v' && s[e] != '\n' &&
            !(s[e] == ' ' && (e == 0 || e + 1 == n || s[e + 1] == ' ' || s[e - 1] == ' ')))
            e++;
        if (e > i) xsafe(o, s + i, e - i);
        if (e == n) break;
        if (s[e] == ' ') {
            int k = 0;
            while (e + k < n && s[e + k] == ' ') k++;
            putf(o, k > 1 ? "<text:s text:c=\"%d\"/>" : "<text:s/>", k);
            e += k;
        } else put(o, s[e++] == '\t' ? "<text:tab/>" : "<text:line-break/>", -1);
        i = e;
    }
}

static u32 rgb6(color c) { return c == RGB(0x000001) ? 0 : c & 0xFFFFFF; }

void odf_look(struct odf *f, struct str *o, const struct rdoc *d, struct cattr a, struct cattr b, bool full) {
    if (full || a.font != b.font) {
        const char *n = odf_font(f, d->font[a.font < d->nfont ? a.font : 0]);
        put(o, " style:font-name=\"", -1);
        xsafe(o, n, -1);
        put(o, "\"", 1);
    }
    if (full || a.size != b.size) putf(o, " fo:font-size=\"%gpt\"", a.size / 2.0);
    int x = full ? 0xFF : a.fl ^ b.fl;
    if (x & C_BOLD) putf(o, " fo:font-weight=\"%s\"", a.fl & C_BOLD ? "bold" : "normal");
    if (x & C_ITALIC) putf(o, " fo:font-style=\"%s\"", a.fl & C_ITALIC ? "italic" : "normal");
    if (x & C_UNDER)
        put(o,
            a.fl & C_UNDER
                ? " style:text-underline-style=\"solid\" style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\""
                : " style:text-underline-style=\"none\"",
            -1);
    if (x & C_STRIKE) putf(o, " style:text-line-through-style=\"%s\"", a.fl & C_STRIKE ? "solid" : "none");
    if (!full && x & (C_SUPER | C_SUB))
        putf(o, " style:text-position=\"%s\"", a.fl & C_SUPER ? "super 64%" : a.fl & C_SUB ? "sub 64%" : "0% 100%");
    if (a.col != b.col || full)
        putf(o, a.col ? " fo:color=\"#%06x\"" : " fo:color=\"#000000\" style:use-window-font-color=\"true\"",
            rgb6(a.col));
    if (a.hi != b.hi)
        putf(o, a.hi ? " fo:background-color=\"#%06x\"" : " fo:background-color=\"transparent\"", rgb6(a.hi));
}

void odf_tabs(struct str *o, const struct pattr *a) {  // their places count from the left indent
    static const char *const H[] = { "left", "center", "right", "char\" style:char=\"." },
                             *const L[] = { "", " style:leader-style=\"dotted\" style:leader-text=\".\"",
                                 " style:leader-style=\"solid\" style:leader-text=\"_\"",
                                 " style:leader-style=\"dash\" style:leader-text=\"-\"" };
    if (!a->tab[0]) {
        put(o, "/>", 2);
        return;
    }
    put(o, "><style:tab-stops>", -1);
    for (int i = 0; i < RD_TABS && a->tab[i]; i++)
        putf(o, "<style:tab-stop style:position=\"%.4gpt\" style:type=\"%s\"%s/>",
            TAB_AT(a->tab[i]) - (a->list ? 0 : a->left), H[TAB_HOW(a->tab[i])], L[TAB_LEAD(a->tab[i])]);
    put(o, "</style:tab-stops></style:paragraph-properties>", -1);
}

void odf_para(struct str *o, const struct pattr *a, const struct pattr *b, bool full) {
    if (full || a->align != b->align)
        putf(o, " fo:text-align=\"%s\"",
            a->align == A_CENTER        ? "center"
                : a->align == A_RIGHT   ? "end"
                : a->align == A_JUSTIFY ? "justify"
                                        : "start");
    if (!a->list) {
        if (full || a->left != b->left) putf(o, " fo:margin-left=\"%.4gpt\"", a->left);
        if (full || a->right != b->right) putf(o, " fo:margin-right=\"%.4gpt\"", a->right);
        if (full || a->first != b->first) putf(o, " fo:text-indent=\"%.4gpt\"", a->first);
    } else if (a->hang > 0) putf(o, " fo:margin-left=\"%.4gpt\" fo:text-indent=\"%.4gpt\"", a->left, -a->hang);
    if (full || a->before != b->before) putf(o, " fo:margin-top=\"%.4gpt\"", a->before);
    if (full || a->after != b->after) putf(o, " fo:margin-bottom=\"%.4gpt\"", a->after);
    if (a->fix && (full || a->fix != b->fix))
        putf(o, a->fix > 0 ? " fo:line-height=\"%.4gpt\"" : " style:line-height-at-least=\"%.4gpt\"", fabsf(a->fix));
    else if (full || a->line != b->line || a->fix != b->fix)
        putf(o, " fo:line-height=\"%.0f%%\"", (a->line > 0 ? a->line : 1) * 100);
    int k = full ? a->keep : a->keep ^ b->keep;
    if (k & KP_NEXT) putf(o, " fo:keep-with-next=\"%s\"", a->keep & KP_NEXT ? "always" : "auto");
    if (k & KP_LINES) putf(o, " fo:keep-together=\"%s\"", a->keep & KP_LINES ? "always" : "auto");
    if (k & KP_LONE)
        putf(o, " fo:widows=\"%d\" fo:orphans=\"%d\"", a->keep & KP_LONE ? 1 : 2, a->keep & KP_LONE ? 1 : 2);
    if (!a->rule &&
        (full ? a->edge != 0
              : a->edge != b->edge ||
                    (a->edge && (a->ecol != b->ecol || a->ewide != b->ewide || a->eroom != b->eroom)))) {
        static const char *const E[] = { "top", "bottom", "left", "right" };
        for (int i = 0; i < 4; i++)
            if (a->edge & 1 << i)
                putf(o, " fo:border-%s=\"%.4gpt solid #%06x\" fo:padding-%s=\"%dpt\"", E[i],
                    MAX(a->ewide / 4.0f, 0.25f), rgb6(a->ecol), E[i], a->eroom);
            else putf(o, " fo:border-%s=\"none\"", E[i]);
    }
    if (a->page_break && !a->tbl) put(o, " fo:break-before=\"page\"", -1);
    if (!a->tbl && a->shade != b->shade)
        putf(o, a->shade ? " fo:background-color=\"#%06x\"" : " fo:background-color=\"transparent\"", rgb6(a->shade));
    if (a->rule) put(o, " fo:border-bottom=\"0.75pt solid #a0a6b2\" fo:padding=\"0pt\"", -1);
}

// ---- odt ----------------------------------------------------------------------------------------
struct odt {
    struct odf f;
    struct rdoc *d;
    int ntab;
    bool band;               // writes a header or footer
    bool lists[512], heads;  // list styles with other numbers (0..) or signs (256..); headings have numbers
};

static void style_name(int i, char *o) {
    static const char *const N[S_FIXED] = { "Standard", "Title", "Subtitle", "Heading_20_1", "Heading_20_2",
        "Heading_20_3", "Heading_20_4", "Quotations", "Preformatted_20_Text", "Caption" };
    if (i < S_FIXED) strcpy(o, N[i]);
    else sprintf(o, "Custom%d", i);
}

static const struct {
    const char *n, *x;
} BAND_F[] = { { "{pages}", "<text:page-count>1</text:page-count>" },
    { "{page}", "<text:page-number text:select-page=\"current\">1</text:page-number>" }, { "{title}", "<text:title/>" },
    { "{date}", "<text:date/>" } };

static void span_out(struct odt *x, struct str *o, const char *s, int n) {  // in a header {page} and so on are fields
    int from = 0;
    for (int i = 0; x->band && i < n; i++)
        for (int k = 0; k < LEN(BAND_F) && s[i] == '{'; k++) {
            int l = strlen(BAND_F[k].n);
            if (n - i < l || memcmp(s + i, BAND_F[k].n, l)) continue;
            if (i > from) odf_span(o, s + from, i - from);
            put(o, BAND_F[k].x, -1);
            from = i + l, i += l - 1;
            break;
        }
    if (from < n) odf_span(o, s + from, n - from);
}

static void runs_out(struct odt *x, const struct para *p) {
    struct rdoc *d = x->d;
    struct str *o = &x->f.body;
    struct cattr base = d->st[p->a.style].c;
    int at = 0;
    for (int r = 0; r < p->nr; r++) {
        struct cattr a = p->r[r].a;
        const char *s = p->s + at;
        int n = p->r[r].n;
        at += n;
        if (!n) continue;
        if (a.pic && a.pic <= d->npic) {
            struct rpic *k = &d->pic[a.pic - 1];
            const char *fr = odf_style(&x->f, "fr", "graphic", "Graphics",
                "<style:graphic-properties style:vertical-pos=\"top\" style:vertical-rel=\"baseline\"/>", NULL);
            for (int i = 0; i + 3 <= n; i += 3) {
                putf(o,
                    "<draw:frame draw:style-name=\"%s\" text:anchor-type=\"as-char\" svg:width=\"%.4gpt\" svg:height=\"%.4gpt\"><draw:image xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>",
                    fr, k->w, k->h, odf_pic(&x->f, k->data, k->n, k->ext));
                if (k->alt) {
                    put(o, "<svg:desc>", -1);
                    xsafe(o, k->alt, -1);
                    put(o, "</svg:desc>", -1);
                }
                put(o, "</draw:frame>", -1);
            }
            continue;
        }
        bool open = a.link && a.link <= d->nlink && (!r || p->r[r - 1].a.link != a.link),
             close = a.link && a.link <= d->nlink && (r + 1 == p->nr || p->r[r + 1].a.link != a.link);
        if (open) {
            put(o, "<text:a xlink:type=\"simple\" xlink:href=\"", -1);
            xsafe(o, d->link[a.link - 1], -1);
            put(o, "\">", 2);
        }
        struct str q = { 0 };
        odf_look(&x->f, &q, d, a, base, false);
        if (q.n) {
            struct str t = { 0 };
            putf(&t, "<style:text-properties%s/>", q.b);
            putf(o, "<text:span text:style-name=\"%s\">", odf_style(&x->f, "T", "text", NULL, t.b, NULL));
            free(t.b);
        }
        span_out(x, o, s, n);
        if (q.n) put(o, "</text:span>", -1);
        free(q.b);
        if (close) put(o, "</text:a>", -1);
    }
}

static void para_out(struct odt *x, int i) {
    struct rdoc *d = x->d;
    struct para *p = d->p[i];
    struct str q = { 0 }, t = { 0 };
    char base[32];
    style_name(p->a.style, base);
    struct pattr a = p->a;
    if (!d->office && a.list && i + 1 < d->np && d->p[i + 1]->a.list) a.after = MIN(a.after, 3);
    if (x->band) a.list = 0;
    odf_para(&q, &a, &d->st[p->a.style].p, false);
    bool tabs = memcmp(a.tab, d->st[p->a.style].p.tab, sizeof(a.tab)) != 0;
    if (q.n || tabs) {
        putf(&t, "<style:paragraph-properties%s", q.n ? q.b : "");
        if (tabs && !a.tab[0]) put(&t, "><style:tab-stops/></style:paragraph-properties>", -1);
        else odf_tabs(&t, tabs ? &a : &(struct pattr){ 0 });
    }
    if (!p->n && p->nr) {  // the size of an empty line
        q.n = 0;
        put(&q, "", 0);
        odf_look(&x->f, &q, d, p->r[0].a, d->st[p->a.style].c, false);
        if (q.n) putf(&t, "<style:text-properties%s/>", q.b);
    }
    const char *st = t.n ? odf_style(&x->f, "P", "paragraph", base, t.b, NULL) : base;
    int h = d->st[p->a.style].outline;
    struct str *o = &x->f.body;
    if (h) {
        putf(o, "<text:h text:style-name=\"%s\" text:outline-level=\"%d\"", st, h);
        if (x->heads && !(p->mw > 0)) put(o, " text:is-list-header=\"true\"", -1);
        if (p->mw > 0 && p->a.start) putf(o, " text:restart-numbering=\"true\" text:start-value=\"%d\"", p->a.start);
        put(o, ">", 1);
    } else putf(o, "<text:p text:style-name=\"%s\">", st);
    runs_out(x, p);
    put(o, h ? "</text:h>" : "</text:p>", -1);
    free(q.b);
    free(t.b);
}

static const char *list_name(struct odt *x, const struct pattr *a) {  // LB LE LT LN, or one with other signs or numbers
    if (a->list == LS_CHECK) return a->checked ? "LT" : "LE";
    if (!a->mark) return a->list == LS_NUMBER ? "LN" : "LB";
    int k = a->mark + (a->list == LS_NUMBER ? 0 : 256);
    x->lists[k] = true;
    static char b[8][8];
    static int at;
    char *o = b[at = (at + 1) & 7];
    snprintf(o, 8, "L%c%d", k < 256 ? 'N' : 'B', a->mark);
    return o;
}

static void flow_out(struct odt *x, int i, int end) {  // paragraphs of one cell or outside of tables
    struct rdoc *d = x->d;
    struct str *o = &x->f.body;
    char open[10][8];
    int no = 0, lid[10];
    for (; i < end; i++) {
        struct para *p = d->p[i];
        int in = no ? MIN(rd_in_item(d, i), no) : 0;
        if (in) {  // goes on below an entry
            for (; no > in; no--) put(o, "</text:list-item></text:list>", -1);
            para_out(x, i);
            continue;
        }
        int lv = p->a.list && !(p->mw > 0) && !x->band ? MIN(p->a.level + 1, 9) : 0;
        const char *want = lv ? list_name(x, &p->a) : "";
        while (no > lv ||
            (no == lv && no && (strcmp(open[no - 1], want) || (p->lid && lid[no - 1] != p->lid && !p->a.start)))) {
            put(o, "</text:list-item></text:list>", -1);
            no--;
        }
        if (lv) {
            if (no == lv) put(o, "</text:list-item>", -1);
            bool fresh = no < lv;
            while (no < lv) {
                strcpy(open[no], no + 1 == lv ? want : "LB");
                lid[no] = p->lid;
                putf(o, "<text:list text:style-name=\"%s\">", open[no++]);
                if (no < lv) put(o, "<text:list-item>", -1);
            }
            if (p->a.list == LS_NUMBER && ((fresh && p->num > 1) || p->a.start))
                putf(o, "<text:list-item text:start-value=\"%d\">", p->num);
            else put(o, "<text:list-item>", -1);
        }
        para_out(x, i);
    }
    while (no--) put(o, "</text:list-item></text:list>", -1);
}

static int table_out(struct odt *x, int i) {  // the table that starts with paragraph i; returns the place after it
    struct rdoc *d = x->d;
    struct str *o = &x->f.body;
    u32 id = d->p[i]->a.tbl;
    struct rtable *t = rd_table(d, id), none = { .ncol = 1, .w = { 200 } };
    if (!t) t = &none;
    float sum = 0;
    for (int k = 0; k < t->ncol; k++) sum += t->w[k];
    const char *ts = odf_style(&x->f, "Table", "table", NULL,
        sfmt(
            "<style:table-properties style:width=\"%.4gpt\" table:align=\"%s\"%s fo:margin-top=\"0pt\" fo:margin-bottom=\"7pt\" table:border-model=\"collapsing\"/>",
            sum,
            t->at == A_CENTER      ? "center"
                : t->at == A_RIGHT ? "right"
                                   : "left",
            t->at || !t->left ? "" : sfmt(" fo:margin-left=\"%.4gpt\"", t->left)),
        NULL);
    putf(o, "<table:table table:name=\"Table%d\" table:style-name=\"%s\">", ++x->ntab, ts);
    for (int k = 0; k < t->ncol; k++)
        putf(o, "<table:table-column table:style-name=\"%s\"/>",
            odf_style(&x->f, "Co", "table-column", NULL,
                sfmt("<style:table-column-properties style:column-width=\"%.4gpt\"/>", t->w[k]), NULL));
    bool head = false, first = true;
    while (i < d->np && d->p[i]->a.tbl == id) {
        int row = d->p[i]->a.row, at = 0;
        if (first && d->p[i]->a.head) {
            put(o, "<table:table-header-rows>", -1);
            head = true;
        }
        if (head && !d->p[i]->a.head) {
            put(o, "</table:table-header-rows>", -1);
            head = false;
        }
        first = false;
        if (d->p[i]->a.high)
            putf(o, "<table:table-row table:style-name=\"%s\">",
                odf_style(&x->f, "Ro", "table-row", NULL,
                    sfmt("<style:table-row-properties style:min-row-height=\"%gpt\"/>", d->p[i]->a.high / 2.0), NULL));
        else put(o, "<table:table-row>", -1);
        while (i < d->np && d->p[i]->a.tbl == id && d->p[i]->a.row == row) {
            struct pattr a = d->p[i]->a;
            int e = i, span = CLAMP(a.span, 1, MAX(1, t->ncol - a.col)), down = 1;
            while (e < d->np && d->p[e]->a.tbl == id && d->p[e]->a.row == row && d->p[e]->a.col == a.col) e++;
            for (; at < a.col; at++) put(o, "<table:table-cell/>", -1);
            if (a.vjoin) {
                for (int k = 0; k < span; k++) put(o, "<table:covered-table-cell/>", -1);
            } else {
                for (int k = e; k < d->np && d->p[k]->a.tbl == id && d->p[k]->a.row <= row + down; k++)
                    if (d->p[k]->a.row == row + down && d->p[k]->a.col == a.col) {
                        if (!d->p[k]->a.vjoin) break;
                        down++;
                    }
                struct str c = { 0 };
                putf(&c,
                    "<style:table-cell-properties fo:padding-left=\"%.4gpt\" fo:padding-right=\"%.4gpt\" fo:padding-top=\"%.4gpt\" fo:padding-bottom=\"%.4gpt\" fo:border=\"%s\"",
                    t->side, t->side, t->pad, t->pad,
                    t->lines ? sfmt("0.5pt solid #%06x", rgb6(t->grid ? t->grid : RGB(0xB0B5C0))) : "none");
                if (a.shade) putf(&c, " fo:background-color=\"#%06x\"", rgb6(a.shade));
                if (a.va) putf(&c, " style:vertical-align=\"%s\"", a.va == VC_MIDDLE ? "middle" : "bottom");
                put(&c, "/>", 2);
                putf(o, "<table:table-cell table:style-name=\"%s\" office:value-type=\"string\"",
                    odf_style(&x->f, "Ce", "table-cell", NULL, c.b, NULL));
                free(c.b);
                if (span > 1) putf(o, " table:number-columns-spanned=\"%d\"", span);
                if (down > 1) putf(o, " table:number-rows-spanned=\"%d\"", down);
                put(o, ">", 1);
                flow_out(x, i, e);
                put(o, "</table:table-cell>", -1);
                for (int k = 1; k < span; k++) put(o, "<table:covered-table-cell/>", -1);
            }
            at = a.col + span;
            i = e;
        }
        for (; at < t->ncol; at++) put(o, "<table:table-cell/>", -1);
        put(o, "</table:table-row>", -1);
    }
    if (head) put(o, "</table:table-header-rows>", -1);
    put(o, "</table:table>", -1);
    return i;
}

void odf_number(struct str *o, const struct pattr *a, bool head) {
    int k = list_kind(a, head), e = list_end(a, head);
    putf(o, " text:level=\"%d\" style:num-format=\"%c\"", a->level + 1, list_letter(k));
    if (e == NE_BOTH) put(o, " style:num-prefix=\"(\"", -1);
    if (e != NE_NONE) putf(o, " style:num-suffix=\"%s\"", e == NE_DOT ? "." : ")");
    if (k == NK_ALL && a->level) putf(o, " text:display-levels=\"%d\"", a->level + 1);
}

static void lists_out(struct odt *x, struct str *o) {
    static const char *const N[] = { "LB", "LE", "LT", "LN" };
    for (int q = 0; q < 4 + LEN(x->lists); q++) {
        if (q >= 4 && !x->lists[q - 4]) continue;
        int k = q < 4 ? q : q - 4 < 256 ? 3 : 0;
        if (q < 4) putf(o, "<text:list-style style:name=\"%s\">", N[q]);
        else putf(o, "<text:list-style style:name=\"L%c%d\">", k ? 'N' : 'B', (q - 4) & 255);
        for (int l = 0; l < 10; l++) {
            struct pattr a = { .list = k == 3 ? LS_NUMBER
                    : k                       ? LS_CHECK
                                              : LS_BULLET,
                .checked = k == 2,
                .level = l,
                .mark = q < 4 ? 0 : (q - 4) & 255 };
            if (k == 3) {
                put(o, "<text:list-level-style-number", -1);
                odf_number(o, &a, false);
                put(o, ">", 1);
            } else
                putf(o, "<text:list-level-style-bullet text:level=\"%d\" text:bullet-char=\"%s\">", l + 1,
                    list_sign(&a));
            putf(o,
                "<style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\"><style:list-level-label-alignment text:label-followed-by=\"listtab\" text:list-tab-stop-position=\"%dpt\" fo:text-indent=\"-16pt\" fo:margin-left=\"%dpt\"/></style:list-level-properties>",
                20 * (l + 1), 20 * (l + 1));
            put(o, k == 3 ? "</text:list-level-style-number>" : "</text:list-level-style-bullet>", -1);
        }
        put(o, "</text:list-style>", -1);
    }
}

static void band_out(struct str *o, const char *t, const char *style) {  // "left|centre|right" with {page} and so on
    putf(o, "<text:p text:style-name=\"%s\">", style);
    while (*t) {
        if (*t == '|') {
            put(o, "<text:tab/>", -1);
            t++;
            continue;
        }
        int i = 0;
        while (i < LEN(BAND_F) && strncmp(t, BAND_F[i].n, strlen(BAND_F[i].n))) i++;
        if (i < LEN(BAND_F)) {
            put(o, BAND_F[i].x, -1);
            t += strlen(BAND_F[i].n);
            continue;
        }
        int n = 1;
        while (t[n] && t[n] != '|' && t[n] != '{') n++;
        odf_span(o, t, n);
        t += n;
    }
    put(o, "</text:p>", -1);
}

static void body_out(struct odt *x) {
    struct rdoc *d = x->d;
    for (int i = 0; i < d->np;) {
        if (d->p[i]->a.tbl) {
            i = table_out(x, i);
            continue;
        }
        int e = i;
        while (e < d->np && !d->p[e]->a.tbl) e++;
        flow_out(x, i, e);
        i = e;
    }
}

int odt_save(struct rdoc *d, const char *path) {
    struct odt *x = calloc(1, sizeof(*x));
    x->d = d;
    odf_open(&x->f, "application/vnd.oasis.opendocument.text");
    if (d->stale) rd_layout(d);  // the numbers of the lists
    x->heads = rd_head_list(d) > 0;
    struct str *o = &x->f.body, s = { 0 }, band[4] = { 0 }, early = { 0 };
    for (int k = 0; k < 4; k++) {  // headers and footers first: their looks also belong into the file of the styles
        if (!d->band[k].np || (k > 1 && !d->skip_first)) continue;
        struct para **p = d->p;
        int np = d->np;
        d->p = d->band[k].p, d->np = d->band[k].np, x->band = true;
        body_out(x);
        d->p = p, d->np = np, x->band = false;
        band[k] = *o;
        *o = (struct str){ 0 };
    }
    if (x->f.sty.n) put(&early, x->f.sty.b, x->f.sty.n);
    body_out(x);
    // styles.xml first: it declares the fonts of the named styles
    struct str n = { 0 };
    put(&n, "<office:styles><style:default-style style:family=\"paragraph\"><style:paragraph-properties", -1);
    putf(&n, " style:tab-stop-distance=\"%.4gpt\"/><style:text-properties", d->tabs > 1 ? d->tabs : 36);
    odf_look(&x->f, &n, d, d->st[0].c, (struct cattr){ 0 }, true);
    put(&n,
        " fo:language=\"en\" fo:country=\"US\"/></style:default-style><style:default-style style:family=\"table\"><style:table-properties table:border-model=\"collapsing\"/></style:default-style>",
        -1);
    for (int i = 0; i < d->nst; i++) {
        char id[32], nx[32];
        style_name(i, id);
        style_name(d->st[i].next, nx);
        putf(&n, "<style:style style:name=\"%s\" style:display-name=\"", id);
        xsafe(&n, i ? d->st[i].name : "Standard", -1);
        putf(&n, "\" style:family=\"paragraph\"%s style:next-style-name=\"%s\" style:class=\"text\"",
            i ? " style:parent-style-name=\"Standard\"" : "", nx);
        if (d->st[i].outline) putf(&n, " style:default-outline-level=\"%d\"", d->st[i].outline);
        put(&n, "><style:paragraph-properties", -1);
        struct pattr sp = d->st[i].p;
        if (d->st[i].outline) sp.keep |= KP_NEXT;
        odf_para(&n, &sp, &d->st[0].p, true);
        odf_tabs(&n, &d->st[i].p);
        put(&n, "<style:text-properties", -1);
        odf_look(&x->f, &n, d, d->st[i].c, d->st[0].c, false);
        put(&n, "/></style:style>", -1);
    }
    float tw = d->pw - d->ml - d->mr;
    for (int f = 0; f < 2; f++)
        if (!band[f].n && *(f ? d->foot : d->head))
            putf(&n,
                "<style:style style:name=\"%s\" style:family=\"paragraph\" style:parent-style-name=\"Standard\" style:class=\"extra\"><style:paragraph-properties fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\"><style:tab-stops><style:tab-stop style:position=\"%.4gpt\" style:type=\"center\"/><style:tab-stop style:position=\"%.4gpt\" style:type=\"right\"/></style:tab-stops></style:paragraph-properties><style:text-properties fo:font-size=\"9pt\" fo:color=\"#667085\"/></style:style>",
                f ? "Footer" : "Header", tw / 2, tw);
    put(&n,
        "<style:style style:name=\"Graphics\" style:family=\"graphic\"><style:graphic-properties text:anchor-type=\"as-char\" style:wrap=\"none\"/></style:style>",
        -1);
    if (rd_head_list(d)) {
        put(&n, "<text:outline-style style:name=\"Outline\">", -1);
        for (int l = 0; l < 9; l++) {
            struct pattr a = { .list = LS_NUMBER, .level = l };
            for (int i = 0; i < d->np; i++)
                if (d->p[i]->mw > 0 && d->st[d->p[i]->a.style].outline == l + 1) {
                    a.mark = d->p[i]->a.mark;
                    break;
                }
            put(&n, "<text:outline-level-style", -1);
            if (l < 4) odf_number(&n, &a, true);
            else putf(&n, " text:level=\"%d\" style:num-format=\"\"", l + 1);
            put(&n,
                "><style:list-level-properties text:list-level-position-and-space-mode=\"label-alignment\"><style:list-level-label-alignment text:label-followed-by=\"space\"/></style:list-level-properties></text:outline-level-style>",
                -1);
        }
        put(&n, "</text:outline-style>", -1);
    }
    put(&n, "</office:styles>", -1);
    float mt = d->mt, mb = d->mb, hh = 0, fh = 0;
    bool hs = band[0].n || band[2].n || *d->head, fs = band[1].n || band[3].n || *d->foot;
    if (hs) {
        mt = d->hy > 0 ? MIN(d->hy, d->mt) : MAX(0, d->mt / 2 - 7);
        hh = d->mt - mt;
    }
    if (fs) {
        mb = d->fy > 0 ? MIN(d->fy, d->mb) : MAX(0, d->mb / 2 - 7);
        fh = d->mb - mb;
    }
    put(&n, "<office:automatic-styles>", -1);
    if (early.n) put(&n, early.b, early.n);
    free(early.b);
    putf(&n,
        "<style:page-layout style:name=\"pm1\"><style:page-layout-properties fo:page-width=\"%.5gpt\" fo:page-height=\"%.5gpt\" style:print-orientation=\"%s\" fo:margin-top=\"%.4gpt\" fo:margin-bottom=\"%.4gpt\" fo:margin-left=\"%.4gpt\" fo:margin-right=\"%.4gpt\"/>",
        d->pw, d->ph > 0 ? d->ph : 841.9, d->pw > d->ph && d->ph > 0 ? "landscape" : "portrait", mt, mb, d->ml, d->mr);
    if (hh > 0)
        putf(&n,
            "<style:header-style><style:header-footer-properties fo:min-height=\"%.4gpt\" fo:margin-bottom=\"0pt\"/></style:header-style>",
            hh);
    if (fh > 0)
        putf(&n,
            "<style:footer-style><style:header-footer-properties fo:min-height=\"%.4gpt\" fo:margin-top=\"0pt\"/></style:footer-style>",
            fh);
    put(&n,
        "</style:page-layout></office:automatic-styles><office:master-styles><style:master-page style:name=\"Standard\" style:page-layout-name=\"pm1\">",
        -1);
    for (int f = 0; f < 2; f++) {
        const char *w = f ? "footer" : "header", *plain = f ? d->foot : d->head;
        if (!(f ? fs : hs)) continue;
        putf(&n, "<style:%s>", w);
        if (band[f].n) put(&n, band[f].b, band[f].n);
        else band_out(&n, plain, f ? "Footer" : "Header");
        putf(&n, "</style:%s>", w);
        if (d->skip_first) putf(&n, "<style:%s-first>%s</style:%s-first>", w, band[2 + f].n ? band[2 + f].b : "", w);
    }
    for (int k = 0; k < 4; k++) free(band[k].b);
    put(&n, "</style:master-page></office:master-styles></office:document-styles>", -1);
    odf_head(&s, "document-content");
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls><office:automatic-styles>", x->f.fonts.b);
    lists_out(x, &s);
    put(&s, x->f.sty.b, x->f.sty.n);
    put(&s, "</office:automatic-styles><office:body><office:text>", -1);
    put(&s, o->b, o->n);
    free(o->b);
    *o = (struct str){ 0 };
    put(&s, "</office:text></office:body></office:document-content>", -1);
    odf_xml(&x->f, "content.xml", &s);
    odf_head(&s, "document-styles");
    putf(&s, "<office:font-face-decls>%s</office:font-face-decls>", x->f.fonts.b);
    put(&s, n.b, n.n);
    free(n.b);
    odf_xml(&x->f, "styles.xml", &s);
    if (d->office) odf_head(&s, "document-settings");  // our own files have none: their distances follow our rules
    if (d->office)
        putf(&s,
            "<office:settings><config:config-item-set config:name=\"ooo:configuration-settings\"><config:config-item config:name=\"AddParaTableSpacing\" config:type=\"boolean\">%s</config:config-item><config:config-item config:name=\"AddParaSpacingToTableCells\" config:type=\"boolean\">true</config:config-item></config:config-item-set></office:settings></office:document-settings>",
            d->office && d->larger ? "false" : "true");
    if (d->office) odf_xml(&x->f, "settings.xml", &s);
    odf_meta(&x->f, d->title, d->author);
    int r = odf_save(&x->f, path), e = errno;
    free(x);
    errno = e;
    return r;
}
