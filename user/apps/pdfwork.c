// SPDX-License-Identifier: GPL-3.0-or-later
// What can be done on the pages of a PDF file, see pdfedit.h: notes, forms, pictures, text that stands there already.
#include "pdfedit.h"
#include "pdfnote.h"
#include "pdf.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

void pe_now(char *b, int n);

static void nums(struct text *s, int n, const float *v) {
    for (int i = 0; i < n; i++) tx_num(s, roundf(v[i] * 1000) / 1000), tx_add(s, " ", 1);
}

static void rect_of(struct pdfin *d, const struct obj *a, float *r) {
    float v[4] = { 0 };
    pd_floats(d, pd_get(d, a, "Rect"), v, 4);
    r[0] = MIN(v[0], v[2]), r[1] = MIN(v[1], v[3]), r[2] = MAX(v[0], v[2]), r[3] = MAX(v[1], v[3]);
}

static char *said(struct pdfin *d, const struct obj *o) {  // malloc'ed, NULL when empty
    char *s = NULL;
    if (o->t == O_STREAM) {
        size_t n = 0;
        u8 *b = pd_bytes(d, o, &n, 1 << 20);
        struct obj t = { O_STR, (int)n, { .s = (char *)b } };
        if (b && (s = malloc(n * 3 + 4))) pd_str(&t, s, n * 3 + 4);
        free(b);
    } else if (o->t == O_STR && o->n) {
        if ((s = malloc(o->n * 3 + 4))) pd_str(o, s, o->n * 3 + 4);
    } else if (o->t == O_NAME && *o->s) s = strdup(o->s);
    if (s && !*s) free(s), s = NULL;
    return s;
}

static void when_of(const char *s, char *b, int n) {  // D:20261227190000+05'30'
    int y, m, d, h = 0, i = 0;
    static const char *const M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov",
        "Dec" };
    if (!strncmp(s, "D:", 2)) s += 2;
    int k = sscanf(s, "%4d%2d%2d%2d%2d", &y, &m, &d, &h, &i);
    if (k < 3 || m < 1 || m > 12) *b = 0;
    else if (k < 5) snprintf(b, n, "%d %s %d", d, M[m - 1], y);
    else snprintf(b, n, "%d %s %d, %02d:%02d", d, M[m - 1], y, h, i);
}

// ---- notes ----------------------------------------------------------------------------------------------------------
int pe_notes(const struct pdoc *e, int page, struct pnote **list) {
    struct pdfin *d = pe_d(e, page);
    const struct obj *an = pd_get(d, pe_dict(e, page), "Annots");
    struct pnote *l = NULL;
    int n = 0;
    for (int i = 0; an->t == O_ARR && i < an->n && n < 5000; i++) {
        const struct obj *a = pd_at(d, an, i);
        const char *kind = pd_name(pd_get(d, a, "Subtype"));
        if (a->t != O_DICT || !*kind || !strcmp(kind, "Popup") || !strcmp(kind, "Link") || !strcmp(kind, "Widget"))
            continue;
        if (pd_int(pd_get(d, a, "F"), 0) & 2 || pd_get(d, a, "IRT")->t == O_DICT) continue;
        if (n % 32 == 0 && !(l = realloc(l, (n + 32) * sizeof(*l)))) abort();
        struct pnote *p = &l[n++];
        memset(p, 0, sizeof(*p));
        p->num = an->a[i].t == O_REF ? an->a[i].ref : 0, p->at = i;
        snprintf(p->kind, sizeof(p->kind), "%s", kind),
            snprintf(p->name, sizeof(p->name), "%s", pd_name(pd_get(d, a, "Name")));
        rect_of(d, a, p->r);
        pd_str(pd_get(d, a, "T"), p->who, sizeof(p->who));
        char t[40];
        pd_str(pd_get(d, a, pd_get(d, a, "M")->t == O_STR ? "M" : "CreationDate"), t, sizeof(t)),
            when_of(t, p->when, sizeof(p->when));
        float c[4];
        int k = pd_floats(d, pd_get(d, a, "C"), c, 4);
        p->colored = k > 0;
        p->rgb = k == 1 ? cs_rgb(cs_plain(1), c)
            : k == 3    ? cs_rgb(cs_plain(3), c)
            : k == 4    ? cs_rgb(cs_plain(4), c)
                        : 0;
        p->rgb |= 0xFF000000;
        p->text = said(d, pd_get(d, a, "Contents"));
        p->movable = strcmp(kind, "Highlight") && strcmp(kind, "Underline") && strcmp(kind, "StrikeOut") &&
            strcmp(kind, "Squiggly") && !(pd_int(pd_get(d, a, "F"), 0) & 128);
        p->picture = !strcmp(kind, "Stamp") &&
            pd_get(d, pd_get(d, pd_get(d, pd_get(d, a, "AP"), "N"), "Resources"), "XObject")->t == O_DICT;
    }
    *list = l;
    return n;
}

void pe_notes_free(struct pnote *l, int n) {
    for (int i = 0; i < n; i++) free(l[i].text);
    free(l);
}

static void page_notes(struct pdoc *e, int page, int add, int drop, int turned,
    int to) {  // the list of the page: one more, one less, one that is an object now
    struct pdfin *d = pe_d(e, page);
    const struct obj *p = pe_dict(e, page), *an = pd_get(d, p, "Annots");
    struct text l = { 0 }, t = { 0 };
    tx_f(&l, "[");
    for (int i = 0; an->t == O_ARR && i < an->n; i++) {
        const struct obj *a = &an->a[i];
        if (drop && a->t == O_REF && a->ref == drop) continue;
        if (drop && a->t == O_REF && pd_raw(pd_load(d, a->ref), "Parent")->t == O_REF &&
            pd_raw(pd_load(d, a->ref), "Parent")->ref == drop &&
            pd_is(pd_get(d, pd_load(d, a->ref), "Subtype"), "Popup"))
            continue;
        if (drop && a->t == O_REF && pd_raw(pd_load(d, a->ref), "IRT")->t == O_REF &&
            pd_raw(pd_load(d, a->ref), "IRT")->ref == drop)
            continue;  // answers
        if (i == turned) tx_f(&l, "%d 0 R", to);
        else pd_spell(&l, a, NULL);
        tx_f(&l, " ");
    }
    if (add) tx_f(&l, "%d 0 R", add);
    tx_f(&l, "]");
    pd_with(&t, p, 1, (const char *const[]){ "Annots", l.n > 2 ? l.s : NULL });
    pe_put(e, e->pg[page].src, e->pg[page].num, t.s, t.n, NULL, 0);
    free(t.s), free(l.s);
}

static void w2(u8 *b, int v) { b[0] = v >> 8, b[1] = v; }

// A font with letters that not every program has goes into the file: the same codes, the outlines from our own fonts.
// font: what nt_ready() made; returns the number of an object, 0: not needed or not possible
static int embed(struct pdoc *e, int src, const struct obj *font, const bool *used) {
    struct pdfin *d = e->src[src].d;
    const struct obj *diff = pd_get(d, pd_get(d, font, "Encoding"), "Differences");
    char face[40];
    if (diff->t != O_ARR || !diff->n) return 0;
    snprintf(face, sizeof(face), "%s", pd_name(pd_get(d, font, "BaseFont")));
    struct pfont *f = pf_plain(d, face);
    if (!f->data || !f->nglyph) return 0;
    u32 uni[256];
    memcpy(uni, pf_plain(d, "Helvetica")->uni, sizeof(uni)), uni[' '] = ' ';
    f = pf_plain(d, face);
    for (int i = 0, c = 0; i < diff->n; i++) {
        const struct obj *x = pd_at(d, diff, i);
        if (x->t == O_NUM) c = pd_int(x, 0);
        else if (x->t == O_NAME && c >= 0 && c < 256) uni[c++] = pf_name_unicode(x->s, NULL, NULL);
    }
    u8 *on = calloc(f->nglyph + 1, 1), cm[4 + 16 + 552 + 522] = { 0 }, *a = cm + 20, *b = a + 552;
    if (!on) abort();
    // two tables: codes from F000 on (Windows), codes as they are (Macintosh)
    w2(cm + 2, 2), w2(cm + 4, 1), w2(cm + 10, 20 + 552 - 0), w2(cm + 12, 3), w2(cm + 18, 20);
    w2(a, 4), w2(a + 2, 32 + 512), w2(a + 6, 4), w2(a + 8, 4), w2(a + 10, 1);  // two parts
    w2(a + 14, 0xF0FF), w2(a + 16, 0xFFFF), w2(a + 20, 0xF000), w2(a + 22, 0xFFFF), w2(a + 26, 1), w2(a + 28, 4);
    w2(b, 6), w2(b + 2, 10 + 512), w2(b + 8, 256);
    struct text w = { 0 }, map = { 0 }, t = { 0 };
    int k = 0;
    for (int c = 0; c < 256; c++) {
        int g = used[c] && uni[c] ? pf_glyph(f, uni[c]) : 0;
        w2(a + 32 + 2 * c, g), w2(b + 10 + 2 * c, g), on[g] = 1, k += used[c] && uni[c];
    }
    tx_f(&map,
        "/CIDInit/ProcSet findresource begin 12 dict begin begincmap/CMapName/VX def/CMapType 2 def\n1 begincodespacerange<00><FF>endcodespacerange\n");
    for (int c = 0, left = 0; c < 256; c++) {
        if (!used[c] || !uni[c]) continue;
        if (!left) left = MIN(k, 100), tx_f(&map, "%d beginbfchar\n", left);
        if (uni[c] > 0xFFFF)
            tx_f(&map, "<%02X><%04X%04X>\n", c, 0xD800 + ((uni[c] - 0x10000) >> 10), 0xDC00 + (uni[c] & 0x3FF));
        else tx_f(&map, "<%02X><%04X>\n", c, uni[c]);
        k--;
        if (!--left) tx_f(&map, "endbfchar\n");
    }
    tx_f(&map, "endcmap CMapName currentdict/CMap defineresource pop end end\n");
    size_t n = 0;
    char *file = pdf_subset(f->data, f->len, on, f->nglyph, cm, sizeof(cm), &n);
    size_t z = 0;
    u8 *pack = tdefl_compress_mem_to_heap(file, n, &z, TDEFL_WRITE_ZLIB_HEADER | 300);
    if (!pack) abort();
    tx_f(&t, "<</Filter/FlateDecode/Length1 %zu>>", n);
    int fo = pe_new(e, src, t.s, t.n, pack, z), mo = pe_new(e, src, "<<>>", 4, map.s, map.n);
    t.n = 0;
    tx_f(&t,
        "<</Type/FontDescriptor/FontName/VXABCD+%s/Flags %d/FontBBox[-600 -400 2000 1100]/ItalicAngle %d/Ascent 905/Descent -212/CapHeight 716/StemV %d/FontFile2 %d 0 R>>",
        face, 4 | f->mono | f->serif << 1 | f->italic << 6, f->italic ? -12 : 0, f->bold ? 140 : 80, fo);
    int de = pe_new(e, src, t.s, t.n, NULL, 0);
    for (int c = 0; c < 256; c++) {
        struct obj *no = NULL;
        (void)no;
        float wide = used[c] && uni[c] ? pf_width(f, c, c) : 0;
        int g = used[c] && uni[c] ? pf_glyph(f, uni[c]) : 0;
        if (g && f->hmtx && f->em) {
            u32 at = f->hmtx + 4 * MIN(g, f->nhm - 1);
            if (at + 2 <= f->len) wide = (float)(f->data[at] << 8 | f->data[at + 1]) / f->em;
        }
        tx_num(&w, roundf(wide * 1000)), tx_f(&w, " ");
    }
    t.n = 0;
    tx_f(&t,
        "<</Type/Font/Subtype/TrueType/BaseFont/VXABCD+%s/FirstChar 0/LastChar 255/FontDescriptor %d 0 R/ToUnicode %d 0 R/Widths[",
        face, de, mo);
    tx_add(&t, w.s, w.n), tx_f(&t, "]>>");
    int num = pe_new(e, src, t.s, t.n, NULL, 0);
    mz_free(pack), free(file), free(on), free(w.s), free(map.s), free(t.s);
    return num;
}

static int font_of(struct pdoc *e, int src, const struct ntext *t, const bool *used) {  // as an object
    int num = embed(e, src, &t->obj->o, used);
    if (num) return num;
    struct text f = { 0 };
    pd_spell(&f, &t->obj->o, NULL);
    num = pe_new(e, src, f.s, f.n, NULL, 0);
    free(f.s);
    return num;
}

// the picture of a note; its number, 0: none. box: where it is
static int make_look(struct pdoc *e, int src, const struct obj *a, float *box) {
    struct pdfin *d = e->src[src].d;
    struct change *c = note_look(d, a, 0);
    if (!c) return 0;
    struct text t = { 0 };
    const struct obj *res = pd_get(d, &c->o, "Resources"), *f1 = pd_get(d, pd_get(d, res, "Font"), "F1");
    int own = 0;
    if (pd_get(d, f1, "Encoding")->t == O_DICT) {
        bool used[256] = { 0 };
        struct lex l;
        struct mem m = { 0 };
        lex_mem(&l, d, &m, c->o.st->mem, c->o.st->len);
        for (struct obj o = lex_next(&l); o.t != O_KEY || o.n >= 0; o = lex_next(&l))
            for (int i = 0; o.t == O_STR && i < o.n; i++) used[(u8)o.s[i]] = true;
        lex_done(&l), mem_free(&m);
        own = embed(e, src, f1, used);
    }
    if (own) {
        struct text r = { 0 };
        char ref[40];
        snprintf(ref, sizeof(ref), "<</F1 %d 0 R>>", own);
        pd_with(&r, res, 1, (const char *const[]){ "Font", ref });
        pd_with(&t, &c->o, 1, (const char *const[]){ "Resources", r.s });
        free(r.s);
    } else pd_spell(&t, &c->o.st->dict, NULL);
    float m[6];
    pd_floats(d, pd_get(d, &c->o, "BBox"), box, 4);
    if (pd_floats(d, pd_get(d, &c->o, "Matrix"), m, 6) == 6)
        mat_box(m, (float[]){ box[0], box[1], box[2], box[3] }, box);
    int num = pe_new(e, src, t.s, t.n, c->o.st->mem, c->o.st->len);
    free(t.s), change_free(c);
    return num;
}

static void put_note(struct pdoc *e, int src, int num, const char *text, size_t n, bool look) {
    struct change *c = pd_make(e->src[src].d, 0, text, n, NULL, 0);
    float box[4], r[4];
    int ap = look ? make_look(e, src, &c->o, box) : 0;
    if (ap) {
        struct text t = { 0 }, b = { 0 }, rd = { 0 };
        char ref[40];
        snprintf(ref, sizeof(ref), "<</N %d 0 R>>", ap);
        rect_of(e->src[src].d, &c->o, r);
        const char *kv[6] = { "AP", ref, "Rect", NULL, "RD", NULL };
        bool other = fabsf(r[0] - box[0]) + fabsf(r[1] - box[1]) + fabsf(r[2] - box[2]) + fabsf(r[3] - box[3]) > .01f;
        if (other) {
            float was[4] = { 0 };
            pd_floats(e->src[src].d, pd_get(e->src[src].d, &c->o, "RD"), was, 4);
            tx_f(&b, "["), nums(&b, 4, box), tx_f(&b, "]"), kv[3] = b.s;
            if (pd_is(pd_get(e->src[src].d, &c->o, "Subtype"), "FreeText"))
                tx_f(&rd, "["),
                    nums(&rd, 4,
                        (float[]){ r[0] - box[0] + was[0], r[1] - box[1] + was[1], box[2] - r[2] + was[2],
                            box[3] - r[3] + was[3] }),
                    tx_f(&rd, "]"), kv[5] = rd.s;
        }
        pd_with(&t, &c->o, other ? rd.s ? 3 : 2 : 1, kv);
        pe_put(e, src, num, t.s, t.n, NULL, 0);
        free(t.s), free(b.s), free(rd.s);
    } else pe_put(e, src, num, text, n, NULL, 0);
    change_free(c);
}

int pe_note_add(struct pdoc *e, int page, const char *dict, size_t n) {
    int src = e->pg[page].src, num = pd_fresh(e->src[src].d);
    char now[40], id[40];
    struct text t = { 0 };
    pe_now(now, sizeof(now));
    snprintf(id, sizeof(id), "vx-%llx-%d", (long long)(now_s() * 1000), num);
    struct change *c = pd_make(e->src[src].d, 0, dict, n, NULL, 0);
    char p[24];
    snprintf(p, sizeof(p), "%d 0 R", e->pg[page].num);
    bool has = pd_get(e->src[src].d, &c->o, "AP")->t == O_DICT;
    struct text q = { 0 };
    tx_f(&q, "("), tx_f(&q, "%s)", id);
    pd_with(&t, &c->o, 5, (const char *const[]){ "Type", "/Annot", "P", p, "NM", q.s, "M", now, "CreationDate", now });
    put_note(e, src, num, t.s, t.n, !has);
    page_notes(e, page, num, 0, -1, 0);
    change_free(c), free(t.s), free(q.s);
    return num;
}

int pe_note_own(struct pdoc *e, int page, int at) {
    struct pdfin *d = pe_d(e, page);
    const struct obj *an = pd_get(d, pe_dict(e, page), "Annots");
    if (an->t != O_ARR || at < 0 || at >= an->n) return 0;
    if (an->a[at].t == O_REF) return an->a[at].ref;
    struct text t = { 0 };
    pd_spell(&t, &an->a[at], NULL);
    int num = pe_new(e, e->pg[page].src, t.s, t.n, NULL, 0);
    free(t.s);
    page_notes(e, page, 0, 0, at, num);
    return num;
}

void pe_note_set(struct pdoc *e, int page, int num, const char *const *kv, int n, bool look) {
    int src = e->pg[page].src;
    struct text t = { 0 };
    char now[40];
    const char *all[42];
    pe_now(now, sizeof(now));
    n = MIN(n, 20);
    memcpy(all, kv, n * 2 * sizeof(*all));
    all[2 * n] = "M", all[2 * n + 1] = now;
    pd_with(&t, pd_load(e->src[src].d, num), n + 1, all);
    put_note(e, src, num, t.s, t.n, look);
    free(t.s);
}

void pe_note_delete(struct pdoc *e, int page, int num) { page_notes(e, page, 0, num, -1, 0); }

void pe_note_place(struct pdoc *e, int page, int num, const float *to) {
    int src = e->pg[page].src;
    struct pdfin *d = e->src[src].d;
    const struct obj *a = pd_load(d, num);
    const char *kind = pd_name(pd_get(d, a, "Subtype"));
    float r[4];
    rect_of(d, a, r);
    float w = r[2] - r[0], h = r[3] - r[1], sx = w > .01f ? (to[2] - to[0]) / w : 1,
          sy = h > .01f ? (to[3] - to[1]) / h : 1;
    bool same = fabsf(sx - 1) < .002f && fabsf(sy - 1) < .002f;
    if (same) sx = sy = 1;
    static const char *const K[] = { "QuadPoints", "L", "Vertices", "CL", "InkList" };
    struct text v[6] = { { 0 } }, t = { 0 };
    const char *kv[12];
    int n = 0;
    tx_f(&v[5], "["), nums(&v[5], 4, to), tx_f(&v[5], "]");
    kv[n++] = "Rect", kv[n++] = v[5].s;
    for (int i = 0; i < 5; i++) {
        const struct obj *o = pd_get(d, a, K[i]);
        if (o->t != O_ARR) continue;
        tx_f(&v[i], "[");
        for (int k = 0; k < o->n; k++) {
            const struct obj *p = pd_at(d, o, k);
            if (p->t == O_ARR) {
                tx_f(&v[i], "[");
                for (int m = 0; m < p->n; m++)
                    nums(&v[i], 1,
                        (float[]){ m & 1 ? to[1] + (pd_num(pd_at(d, p, m), 0) - r[1]) * sy
                                         : to[0] + (pd_num(pd_at(d, p, m), 0) - r[0]) * sx });
                tx_f(&v[i], "]");
            } else
                nums(&v[i], 1,
                    (float[]){ k & 1 ? to[1] + (pd_num(p, 0) - r[1]) * sy : to[0] + (pd_num(p, 0) - r[0]) * sx });
        }
        tx_f(&v[i], "]");
        kv[n++] = K[i], kv[n++] = v[i].s;
    }
    pd_with(&t, a, n / 2, kv);
    bool look = !same && strcmp(kind, "Stamp") && strcmp(kind, "Text") && strcmp(kind, "FileAttachment");
    put_note(e, src, num, t.s, t.n, look || (strcmp(kind, "Stamp") && pd_get(d, a, "AP")->t != O_DICT));
    free(t.s);
    for (int i = 0; i < 6; i++) free(v[i].s);
}

// ---- commands of our own on a page ----------------------------------------------------------------------------------
struct depth {
    int now, least;
};
static void count_q(void *arg, int op, const char *key, const struct obj *v, int n, i64 from, i64 to) {
    struct depth *d = arg;
    if (!strcmp(key, "q")) d->now++;
    else if (!strcmp(key, "Q") && d->now > 0) d->now--;
}

static void page_res(struct pdoc *e, int page, const char *const *res, int n,
    struct text *out) {  // the resources of the page with n more: kind, name, value
    struct pdfin *d = pe_d(e, page);
    struct pdpage p;
    pd_page(d, pe_i(e, page), &p);
    const char *kv[40];
    struct text v[20] = { { 0 } };
    int k = 0;
    for (int i = 0; i < n; i++) {
        bool first = true;
        for (int j = 0; j < i; j++) first &= strcmp(res[3 * j], res[3 * i]);
        if (!first || k == 20) continue;
        const char *in[80];
        int m = 0;
        for (int j = i; j < n && m < 40; j++)
            if (!strcmp(res[3 * j], res[3 * i])) in[2 * m] = res[3 * j + 1], in[2 * m + 1] = res[3 * j + 2], m++;
        pd_with(&v[k], pd_get(d, p.res, res[3 * i]), m, in);
        kv[2 * k] = res[3 * i], kv[2 * k + 1] = v[k].s, k++;
    }
    pd_with(out, p.res, k, kv);
    for (int i = 0; i < k; i++) free(v[i].s);
}

void pe_overlay(struct pdoc *e, int page, const char *ops, size_t n, const char *const *res, int nres, bool below) {
    int src = e->pg[page].src;
    struct pdfin *d = e->src[src].d;
    struct text l = { 0 }, r = { 0 }, t = { 0 };
    const struct obj *p = pe_dict(e, page), *c = pd_get(d, p, "Contents"), *cr = pd_raw(p, "Contents");
    int parts = c->t == O_ARR ? c->n : c->t == O_STREAM ? 1 : 0;
    bool shut = false;  // what was there is between q and Q already
    for (int i = 0; i < parts; i++) shut |= pd_get(d, c->t == O_ARR ? pd_at(d, c, i) : c, "VxShut")->t != O_NULL;
    int own = pe_new(e, src, "<<>>", 4, ops, n);
    tx_f(&l, "[");
    if (below) tx_f(&l, "%d 0 R ", own);
    if (!shut && parts) tx_f(&l, "%d 0 R ", pe_new(e, src, "<</VxShut true>>", 16, "q\n", 2));
    if (c->t == O_ARR)
        for (int i = 0; i < c->n; i++) pd_spell(&l, &c->a[i], NULL), tx_f(&l, " ");
    else if (parts && cr->t == O_REF) tx_f(&l, "%d 0 R ", cr->ref);
    if (!shut && parts) {
        struct depth q = { 0 };
        struct prhook h = { .arg = &q, .op = count_q };
        struct prjob *j = pr_begin(d, pe_i(e, page), 1, 0, PR_BLANK, &h);
        pr_rows(j, 0, pr_h(j), NULL, 0), pr_end(j);
        struct text z = { 0 };
        tx_f(&z, "\n");
        for (int i = 0; i <= MIN(q.now, 200); i++) tx_f(&z, "Q ");
        tx_f(&z, "\n");
        tx_f(&l, "%d 0 R ", pe_new(e, src, "<<>>", 4, z.s, z.n));
        free(z.s);
        p = pe_dict(e, page);
    }
    if (!below) tx_f(&l, "%d 0 R", own);
    tx_f(&l, "]");
    if (nres) page_res(e, page, res, nres, &r), p = pe_dict(e, page);
    pd_with(&t, p, nres ? 2 : 1, (const char *const[]){ "Contents", l.s, "Resources", r.s });
    pe_put(e, src, e->pg[page].num, t.s, t.n, NULL, 0);
    free(t.s), free(l.s), free(r.s);
}

static void upright(
    const struct pdpage *p, struct text *t) {  // x to the right, y up on the page as it is shown, 0 0 at the lower left
    if (p->turn == 90) nums(t, 6, (float[]){ 0, 1, -1, 0, p->x1, p->y0 });
    else if (p->turn == 180) nums(t, 6, (float[]){ -1, 0, 0, -1, p->x1, p->y1 });
    else if (p->turn == 270) nums(t, 6, (float[]){ 0, -1, 1, 0, p->x0, p->y1 });
    else nums(t, 6, (float[]){ 1, 0, 0, 1, p->x0, p->y0 });
    tx_f(t, "cm\n");
}

void pe_band(struct pdoc *e, const int *list, int n, const struct pband *b) {
    for (int s = 0; s < e->nsrc; s++) {  // each file has its own font object
        struct ntext t;
        int font = 0, gs = 0;
        bool any = false;
        for (int i = 0; i < n; i++) any |= e->pg[list[i]].src == s;
        if (!any) continue;
        nt_begin(&t, e->src[s].d, "Helvetica", b->big, false);
        nt_scan(&t, "0123456789 JanFebMarAprMayJunJulAugSepOctNovDec"), nt_scan(&t, b->text),
            nt_scan(&t, e->src[0].path), nt_ready(&t);
        for (int i = 0; i < n; i++) {
            if (e->pg[list[i]].src != s) continue;
            char line[600];
            int k = 0;
            for (const char *p = b->text; *p && k < 500; p++) {
                if (*p != '%' || !strchr("pndf%", p[1]) || !p[1]) {
                    line[k++] = *p;
                    continue;
                }
                time_t now = time(NULL);
                struct tm m;
                localtime_r(&now, &m);
                const char *f = strrchr(e->src[0].path, '/');
                p++;
                if (*p == 'p') k += snprintf(line + k, 90, "%d", b->first + i);
                else if (*p == 'n') k += snprintf(line + k, 90, "%d", b->first + n - 1);
                else if (*p == 'd') k += strftime(line + k, 90, "%-d %b %Y", &m);
                else if (*p == 'f') k += snprintf(line + k, 90, "%.88s", f ? f + 1 : e->src[0].path);
                else line[k++] = '%';
            }
            line[k] = 0;
            u8 code[600];
            int nc = nt_code(&t, line, code, sizeof(code));
            struct pdpage p;
            pd_page(e->src[s].d, pe_i(e, list[i]), &p);
            float u = p.w > 0 ? (p.turn % 180 ? p.y1 - p.y0 : p.x1 - p.x0) / p.w : 1, W = p.w * u, H = p.h * u,
                  size = b->size * u, w = nt_width(&t, code, nc, size);
            struct text o = { 0 };
            tx_f(&o, "q\n"), upright(&p, &o);
            if (b->alpha < .999f) tx_f(&o, "/VxG gs\n");
            nums(&o, 3, (float[]){ (b->rgb >> 16 & 255) / 255.f, (b->rgb >> 8 & 255) / 255.f, (b->rgb & 255) / 255.f }),
                tx_f(&o, "rg\nBT\n/VxF ");
            if (b->big) {  // across the whole page
                float a = atan2f(H, W), all = hypotf(W, H) * .72f;
                size = MIN(size * all / MAX(w, 1), H * .3f), w = nt_width(&t, code, nc, size);
                float c = cosf(a), si = sinf(a), x = W / 2 - c * w / 2 + si * size * .35f,
                      y = H / 2 - si * w / 2 - c * size * .35f;
                nums(&o, 1, &size), tx_f(&o, "Tf\n"), nums(&o, 6, (float[]){ c, si, -si, c, x, y }), tx_f(&o, "Tm\n");
            } else {
                float m = b->margin * u;
                int col = b->place % 3;
                nums(&o, 1, &size), tx_f(&o, "Tf\n");
                nums(&o, 2,
                    (float[]){ col == 0 ? m
                            : col == 1  ? (W - w) / 2
                                        : W - m - w,
                        b->place < 3 ? H - m - size * .72f : m }),
                    tx_f(&o, "Td\n");
            }
            tx_str(&o, code, nc), tx_f(&o, " Tj\nET\nQ\n");
            if (!font) {
                bool all[256];
                memset(all, 1, sizeof(all));
                font = font_of(e, s, &t, all);
                char g[80];
                gs = pe_new(e, s, g, snprintf(g, sizeof(g), "<</Type/ExtGState/ca %.3f/CA %.3f>>", b->alpha, b->alpha),
                    NULL, 0);
            }
            char fr[24], gr[24];
            snprintf(fr, sizeof(fr), "%d 0 R", font), snprintf(gr, sizeof(gr), "%d 0 R", gs);
            pe_overlay(
                e, list[i], o.s, o.n, (const char *const[]){ "Font", "VxF", fr, "ExtGState", "VxG", gr }, 2, false);
            free(o.s);
        }
        nt_end(&t);
    }
}

void pe_flatten(struct pdoc *e, int page, bool forms) {
    struct pdfin *d = pe_d(e, page);
    int src = e->pg[page].src, k = 0;
    const struct obj *an = pd_get(d, pe_dict(e, page), "Annots");
    int n = an->t == O_ARR ? an->n : 0;
    struct text o = { 0 }, left = { 0 }, t = { 0 };
    char (*name)[2][24] = calloc(n + 1, sizeof(*name));
    const char **res = calloc(n + 1, 3 * sizeof(*res));
    if (!name || !res) abort();
    tx_f(&left, "[");
    for (int i = 0; i < n; i++) {
        an = pd_get(d, pe_dict(e, page), "Annots");
        const struct obj *a = pd_at(d, an, i), *ap = pd_get(d, a, "AP"), *raw = pd_raw(ap, "N"), *nn = pd_real(d, raw);
        const char *kind = pd_name(pd_get(d, a, "Subtype"));
        int f = pd_int(pd_get(d, a, "F"), 0), num = 0;
        bool field = !strcmp(kind, "Widget");
        if (!strcmp(kind, "Popup") && !forms) continue;
        if (!strcmp(kind, "Link") || (field && !forms) || (!field && forms) || !strcmp(kind, "Popup")) {
            pd_spell(&left, &an->a[i], NULL), tx_f(&left, " ");
            continue;
        }
        if (f & 2 || f & 32 || pd_get(d, a, "IRT")->t == O_DICT) continue;
        if (nn->t == O_DICT) {
            const struct obj *as = pd_get(d, a, "AS");
            raw = as->t == O_NAME ? pd_raw(nn, as->s) : &pd_nil, nn = pd_real(d, raw);
        }
        float r[4], b[4], m[6] = { 1, 0, 0, 1, 0, 0 }, q[4];
        rect_of(d, a, r);
        if (nn->t == O_STREAM && raw->t == O_REF && !(field && field_makes_look(d))) {
            num = raw->ref;
            if (pd_floats(d, pd_get(d, nn, "BBox"), b, 4) < 4) continue;
            pd_floats(d, pd_get(d, nn, "Matrix"), m, 6), mat_box(m, b, q);
        } else {
            num = make_look(e, src, a, q), memcpy(r, q, sizeof(r));
            if (!num) continue;
        }
        if (q[2] - q[0] <= 0 || q[3] - q[1] <= 0) continue;
        float sx = (r[2] - r[0]) / (q[2] - q[0]), sy = (r[3] - r[1]) / (q[3] - q[1]);
        snprintf(name[k][0], 24, "VxN%d", num), snprintf(name[k][1], 24, "%d 0 R", num);
        res[3 * k] = "XObject", res[3 * k + 1] = name[k][0], res[3 * k + 2] = name[k][1];
        tx_f(&o, "q\n"), nums(&o, 6, (float[]){ sx, 0, 0, sy, r[0] - q[0] * sx, r[1] - q[1] * sy }),
            tx_f(&o, "cm\n/%s Do\nQ\n", name[k][0]);
        k++;
    }
    tx_f(&left, "]");
    if (k) {
        // in parts, because one call takes 40 names at most
        const char *line = o.s;
        for (int at = 0; at < k; at += 30) {
            int m = MIN(30, k - at);
            const char *end = line;
            for (int i = 0; i < m; i++) end = strstr(end, "\nQ\n") + 3;
            pe_overlay(e, page, line, end - line, res + 3 * at, m, false);
            line = end;
        }
    }
    pd_with(&t, pe_dict(e, page), 1, (const char *const[]){ "Annots", left.n > 2 ? left.s : NULL });
    pe_put(e, src, e->pg[page].num, t.s, t.n, NULL, 0);
    free(t.s), free(left.s), free(o.s), free(name), free(res);
}

// ---- forms ----------------------------------------------------------------------------------------------------------
static const char *on_state(struct pdfin *d, const struct obj *a) {  // what a box is called when it is ticked
    const struct obj *n = pd_get(d, pd_get(d, a, "AP"), "N"), *dn = pd_get(d, pd_get(d, a, "AP"), "D");
    for (int i = 0; n->t == O_DICT && i < n->n; i++)
        if (strcmp(n->a[2 * i].s, "Off")) return n->a[2 * i].s;
    for (int i = 0; dn->t == O_DICT && i < dn->n; i++)
        if (strcmp(dn->a[2 * i].s, "Off")) return dn->a[2 * i].s;
    return "Yes";
}

int pe_fields(const struct pdoc *e, int page, struct pfield **list) {
    struct pdfin *d = pe_d(e, page);
    const struct obj *an = pd_get(d, pe_dict(e, page), "Annots");
    struct pfield *l = NULL;
    int n = 0;
    for (int i = 0; an->t == O_ARR && i < an->n && n < 5000; i++) {
        const struct obj *a = pd_at(d, an, i);
        if (an->a[i].t != O_REF || !pd_is(pd_get(d, a, "Subtype"), "Widget") || pd_int(pd_get(d, a, "F"), 0) & 2)
            continue;
        const char *ft = pd_name(pd_up(d, a, "FT"));
        if (n % 32 == 0 && !(l = realloc(l, (n + 32) * sizeof(*l)))) abort();
        struct pfield *f = &l[n];
        memset(f, 0, sizeof(*f));
        f->num = f->field = an->a[i].ref, f->flags = pd_int(pd_up(d, a, "Ff"), 0),
        f->limit = pd_int(pd_up(d, a, "MaxLen"), 0);
        const struct obj *o = a;
        for (int up = 0; up < 20 && pd_get(d, o, "FT")->t == O_NULL && pd_get(d, o, "T")->t == O_NULL &&
            pd_raw(o, "Parent")->t == O_REF;
            up++)
            f->field = pd_raw(o, "Parent")->ref, o = pd_load(d, f->field);
        rect_of(d, a, f->r);
        f->fixed = f->flags & 1 || pd_int(pd_get(d, a, "F"), 0) & 64, f->needed = f->flags & 2;
        const struct obj *v = pd_up(d, a, "V"), *opt = pd_up(d, a, "Opt");
        if (!strcmp(ft, "Btn")) {
            f->kind = f->flags & 0x10000 ? PF_BUTTON : f->flags & 0x8000 ? PF_RADIO : PF_CHECK;
            const struct obj *as = pd_get(d, a, "AS");
            snprintf(f->state, sizeof(f->state), "%s", on_state(d, a));
            f->on = as->t == O_NAME ? strcmp(as->s, "Off") : v->t == O_NAME && !strcmp(v->s, f->state);
            f->value = said(d, f->kind == PF_BUTTON ? pd_get(d, pd_get(d, a, "MK"), "CA") : v);
        } else if (!strcmp(ft, "Ch")) {
            f->kind = f->flags & 0x20000 ? PF_COMBO : PF_LIST, f->many = f->kind == PF_LIST && f->flags & 0x200000;
            f->nopt = opt->t == O_ARR ? MIN(opt->n, 5000) : 0;
            f->opt = calloc(f->nopt + 1, sizeof(char *));
            if (!f->opt) abort();
            f->value = said(d, v->t == O_ARR ? pd_at(d, v, 0) : v);
            for (int k = 0; k < f->nopt; k++) {
                const struct obj *x = pd_at(d, opt, k);
                f->opt[k] = said(d, x->t == O_ARR ? pd_at(d, x, 1) : x);
                if (!f->opt[k]) f->opt[k] = strdup("");
                if (x->t == O_ARR && f->value) {  // the value stands for this line
                    char *key = said(d, pd_at(d, x, 0));
                    if (key && !strcmp(key, f->value)) free(f->value), f->value = strdup(f->opt[k]);
                    free(key);
                }
            }
        } else if (!strcmp(ft, "Tx"))
            f->kind = PF_TEXT, f->many = f->flags & 0x1000, f->secret = f->flags & 0x2000,
            f->comb = f->flags & 0x1000000, f->value = said(d, v);
        else if (!strcmp(ft, "Sig")) f->kind = PF_SIGN, f->on = v->t == O_DICT;
        else continue;
        f->name = said(d, pd_up(d, a, "T")), f->tip = said(d, pd_up(d, a, "TU"));
        n++;
    }
    *list = l;
    return n;
}

void pe_fields_free(struct pfield *l, int n) {
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < l[i].nopt; k++) free(l[i].opt[k]);
        free(l[i].opt), free(l[i].value), free(l[i].name), free(l[i].tip);
    }
    free(l);
}

static void new_look(struct pdoc *e, int src, int num) {  // of a box with text
    struct pdfin *d = e->src[src].d;
    float box[4];
    int ap = make_look(e, src, pd_load(d, num), box);
    char ref[40];
    struct text t = { 0 };
    snprintf(ref, sizeof(ref), "<</N %d 0 R>>", ap);
    pd_with(&t, pd_load(d, num), 1, (const char *const[]){ "AP", ap ? ref : NULL });
    pe_put(e, src, num, t.s, t.n, NULL, 0);
    free(t.s);
}

void pe_fill(struct pdoc *e, int page, const struct pfield *f, const char *value) {
    int src = e->pg[page].src;
    struct pdfin *d = e->src[src].d;
    struct text v = { 0 }, t = { 0 }, ix = { 0 };
    const struct obj *o = pd_load(d, f->field);
    bool box = f->kind == PF_CHECK || f->kind == PF_RADIO;
    if (box) tx_name(&v, *value ? value : "Off");
    else {
        const struct obj *opt = pd_up(d, o, "Opt");
        int hit = -1;
        for (int k = 0; f->kind != PF_TEXT && k < f->nopt; k++)
            if (!strcmp(f->opt[k], value)) {
                hit = k;
                break;
            }
        const struct obj *x = hit >= 0 ? pd_at(d, opt, hit) : &pd_nil;
        if (x->t == O_ARR) pd_spell(&v, pd_at(d, x, 0), NULL);
        else tx_say(&v, value);
        if (hit >= 0) tx_f(&ix, "[%d]", hit);
    }
    pd_with(&t, o, 3, (const char *const[]){ "V", v.s, "RV", NULL, "I", ix.s });
    pe_put(e, src, f->field, t.s, t.n, NULL, 0);
    // all boxes of this field
    int kid[500], n = 0;
    o = pd_load(d, f->field);
    const struct obj *kids = pd_get(d, o, "Kids");
    if (pd_is(pd_get(d, o, "Subtype"), "Widget")) kid[n++] = f->field;
    for (int i = 0; kids->t == O_ARR && i < kids->n && n < 500; i++)
        if (kids->a[i].t == O_REF && pd_is(pd_get(d, pd_load(d, kids->a[i].ref), "Subtype"), "Widget"))
            kid[n++] = kids->a[i].ref;
    if (!n) kid[n++] = f->num;
    for (int i = 0; i < n; i++) {
        if (!box) {
            new_look(e, src, kid[i]);
            continue;
        }
        const struct obj *a = pd_load(d, kid[i]), *nn = pd_get(d, pd_get(d, a, "AP"), "N");
        bool on = *value && (nn->t == O_DICT ? pd_raw(nn, value)->t != O_NULL : kid[i] == f->num),
             none = nn->t != O_DICT && nn->t != O_STREAM;
        struct text as = { 0 }, w = { 0 };
        tx_name(&as, on ? value : "Off");
        pd_with(&w, a, 1, (const char *const[]){ "AS", as.s });
        pe_put(e, src, kid[i], w.s, w.n, NULL, 0);
        free(as.s), free(w.s);
        if (none) {  // no pictures of the two states in the file
            float b[4];
            struct text z = { 0 };
            char ref[60];
            int ap = make_look(e, src, pd_load(d, kid[i]), b);
            if (!ap) continue;
            snprintf(ref, sizeof(ref), "<</N<<%s %d 0 R>>>>", on ? "" : "/Off", ap);
            struct text k = { 0 };
            if (on) tx_f(&k, "<</N<<"), tx_name(&k, value), tx_f(&k, " %d 0 R>>>>", ap);
            pd_with(&z, pd_load(d, kid[i]), 1, (const char *const[]){ "AP", on ? k.s : ref });
            pe_put(e, src, kid[i], z.s, z.n, NULL, 0);
            free(z.s), free(k.s);
        }
    }
    free(v.s), free(t.s), free(ix.s);
}

// ---- pictures -------------------------------------------------------------------------------------------------------
int pe_picture(struct pdoc *e, int src, const char *path, int *w, int *h, char *err, int n) {
    size_t len;
    const u8 *b = file_map(path, &len);
    if (!b) return snprintf(err, n, "The picture cannot be opened"), 0;
    int num = 0;
    struct text t = { 0 };
    struct pixin *p = pixin_open(b, len, 1);
    if (p && len > 4 && b[0] == 0xFF && b[1] == 0xD8 && len < 1500000 && !pixin_turn(p) &&
        (pixin_parts(p) == 1 || pixin_parts(p) == 3)) {  // as it is
        *w = pixin_w(p), *h = pixin_h(p);
        tx_f(&t,
            "<</Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/Device%s/Filter/DCTDecode>>",
            *w, *h, pixin_parts(p) == 1 ? "Gray" : "RGB");
        num = pe_new(e, src, t.s, t.n, b, len);
        pixin_close(p), free(t.s), file_unmap(b, len);
        return num;
    }
    pixin_close(p);
    struct image *m = image_decode_fit(b, len, 2000, 2000);
    file_unmap(b, len);
    if (!m) return snprintf(err, n, "This is no picture that can be read"), 0;
    *w = m->w, *h = m->h;
    size_t dots = (size_t)m->w * m->h, k = 0, z = 0;
    bool clear = false;
    u32 colors = 0;
    for (size_t i = 0; i < dots; i++) clear |= m->px[i] >> 24 != 255, colors += i && m->px[i] != m->px[i - 1];
    if (!clear && colors > dots / 4) {  // a photo
        u8 *j = image_jpeg(m, 88, &k);
        tx_f(&t,
            "<</Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/DCTDecode>>",
            m->w, m->h);
        num = pe_new(e, src, t.s, t.n, j, k);
        free(j);
    } else {
        u8 *raw = malloc(dots * 3);
        if (!raw) abort();
        int mask = 0;
        if (clear) {
            for (size_t i = 0; i < dots; i++) raw[i] = m->px[i] >> 24;
            u8 *c = tdefl_compress_mem_to_heap(raw, dots, &z, TDEFL_WRITE_ZLIB_HEADER | 300);
            tx_f(&t,
                "<</Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray/Filter/FlateDecode>>",
                m->w, m->h);
            mask = pe_new(e, src, t.s, t.n, c, z);
            mz_free(c), t.n = 0;
        }
        for (size_t i = 0; i < dots; i++) {
            u32 c = m->px[i], a = c >> 24;  // the colours are times alpha
            for (int q = 0; q < 3; q++)
                raw[3 * i + q] = a ? MIN(255, ((c >> (16 - 8 * q) & 255) * 255 + a / 2) / a) : 255;
        }
        u8 *c = tdefl_compress_mem_to_heap(raw, dots * 3, &z, TDEFL_WRITE_ZLIB_HEADER | 300);
        tx_f(&t,
            "<</Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB/Filter/FlateDecode",
            m->w, m->h);
        if (mask) tx_f(&t, "/SMask %d 0 R", mask);
        tx_f(&t, ">>");
        num = pe_new(e, src, t.s, t.n, c, z);
        mz_free(c), free(raw);
    }
    image_free(m), free(t.s);
    return num;
}

// ---- text that is there already -------------------------------------------------------------------------------------
struct rglyph {
    int at, nraw;
    u8 raw[4];
    float x, y, dx, dy, adv, gap, word;
    struct pfont *font;
};
struct rop {  // a command that shows text
    int op;
    i64 from, to;
    char key[4];
    struct {
        bool num;
        float v;
        u8 *b;
        int n;
    } *it;
    int nit;
    struct rglyph *g;
    int ng;
    char font[64];  // name in the resources
    float size;
    double aw, ac;  // of "
};
struct collect {
    const int *want;
    int nwant;
    struct rop *op;
    int nop, last;
    char font[64];
    float size;
    bool lost;  // the font was set in a way that cannot be written again
};

static void c_op(void *arg, int op, const char *key, const struct obj *v, int n, i64 from, i64 to) {
    struct collect *c = arg;
    c->last = -1;
    if (!strcmp(key, "Tf") && n >= 2 && v[n - 2].t == O_NAME)
        snprintf(c->font, sizeof(c->font), "%s", v[n - 2].s), c->size = pd_num(&v[n - 1], 0), c->lost = false;
    if (!strcmp(key, "gs")) c->lost = true;  // may set one
    bool in = false;
    for (int i = 0; i < c->nwant; i++) in |= c->want[i] == op;
    if (!in || !n) return;
    if (!(c->op = realloc(c->op, (c->nop + 1) * sizeof(*c->op)))) abort();
    struct rop *r = &c->op[c->last = c->nop++];
    memset(r, 0, sizeof(*r));
    r->op = op, r->from = from, r->to = to, r->size = c->size;
    snprintf(r->key, sizeof(r->key), "%s", key), snprintf(r->font, sizeof(r->font), "%s", c->font);
    if (!strcmp(key, "\"") && n >= 3) r->aw = pd_num(&v[n - 3], 0), r->ac = pd_num(&v[n - 2], 0);
    const struct obj *a = &v[n - 1];
    int k = a->t == O_ARR ? a->n : 1;
    if (!(r->it = calloc(MAX(k, 1), sizeof(*r->it)))) abort();
    for (int i = 0; i < k; i++) {
        const struct obj *x = a->t == O_ARR ? &a->a[i] : a;
        if (x->t == O_NUM) r->it[r->nit].num = true, r->it[r->nit++].v = x->v;
        else if (x->t == O_STR) {
            u8 *b = malloc(x->n + 1);
            if (!b) abort();
            memcpy(b, x->s, x->n);
            r->it[r->nit].b = b, r->it[r->nit++].n = x->n;
        }
    }
}

static void c_glyph(void *arg, const struct prglyph *q) {
    struct collect *c = arg;
    if (q->op < 0 || c->last < 0 || c->op[c->last].op != q->op) return;
    struct rop *r = &c->op[c->last];
    if (r->ng % 64 == 0 && !(r->g = realloc(r->g, (r->ng + 64) * sizeof(*r->g)))) abort();
    struct rglyph *g = &r->g[r->ng++];
    *g = (struct rglyph){ q->at, MIN(q->nraw, 4), { 0 }, q->x, q->y, q->dx, q->dy, q->adv, q->gap, q->word, q->font };
    memcpy(g->raw, q->raw, g->nraw);
}

static void c_free(struct collect *c) {
    for (int i = 0; i < c->nop; i++) {
        for (int k = 0; k < c->op[i].nit; k++) free(c->op[i].it[k].b);
        free(c->op[i].it), free(c->op[i].g);
    }
    free(c->op);
}

struct typed {  // the new letters
    u8 *b;      // codes
    struct {
        int a, n;
        float adv;
    } *l;  // n 0: only room
    int n;
    float adv;  // all of it, 1 = size of the font
};

bool pe_can_type(const struct pdoc *e, int page, const struct ptext *t, int a, int b) {
    if (a >= b || !t->nl) return false;
    const struct pline *l = &t->l[pt_line(t, a)];
    if (l->rtl || b > l->a + l->n) return false;
    for (int i = a; i < b; i++)
        if (!(t->c[i].flags & PT_ADDED) && t->c[i].op < 0) return false;
    return true;
}

struct out {  // a TJ that is being written
    struct text t;
    double num;
    bool open;
};

static void o_num(struct out *o) {
    if (fabs(o->num) > .004) {
        if (!o->open) tx_f(&o->t, "["), o->open = true;
        tx_num(&o->t, round(o->num * 100) / 100), tx_f(&o->t, " ");
    }
    o->num = 0;
}

static void o_code(struct out *o, const u8 *b, int n) {
    o_num(o);
    if (!o->open) tx_f(&o->t, "["), o->open = true;
    size_t k = o->t.n;
    if (k && o->t.s[k - 1] == '>') o->t.n--;  // goes on in the same string
    else tx_f(&o->t, "<");
    for (int i = 0; i < n; i++) tx_f(&o->t, "%02X", b[i]);
    tx_f(&o->t, ">");
}

static void o_shut(struct out *o) {
    o_num(o);
    if (o->open) tx_f(&o->t, "]TJ\n"), o->open = false;
}

bool pe_retype(struct pdoc *e, int page, const struct ptext *t, int a, int b, const char *utf8, char *err, int nerr) {
    int src = e->pg[page].src, un = 0;
    struct pdfin *d = e->src[src].d;
    if (a >= b || !t->nl) return snprintf(err, nerr, "There is no text"), false;
    const struct pline *l = &t->l[pt_line(t, a)];
    if (l->rtl) return snprintf(err, nerr, "Text that is written from right to left cannot be changed yet"), false;
    if (!pe_can_type(e, page, t, a, b))
        return snprintf(err, nerr, "This text is part of a drawing and cannot be changed"), false;
    u32 *u = malloc((strlen(utf8) + 1) * 4);
    if (!u) abort();
    for (const char *p = utf8; *p;) {
        u32 c;
        p += utf8_get(p, &c);
        if (c >= 32) u[un++] = c;
    }
    // what stays at the beginning and at the end
    int p = 0, s = 0, n = b - a;
    while (p < n && p < un && t->c[a + p].u == u[p]) p++;
    while (s < n - p && s < un - p && t->c[b - 1 - s].u == u[un - 1 - s]) s++;
#define SAME(i, k) (t->c[i].op == t->c[k].op && t->c[i].at == t->c[k].at && t->c[i].op >= 0)
    while (p > 0 && a + p < b && SAME(a + p - 1, a + p)) p--;  // a letter that stands for several
    while (s > 0 && b - s > a && SAME(b - s - 1, b - s)) s--;
    int r0 = a + p, r1 = b - s, i0 = p, i1 = un - s;  // gone: r0..r1, new: i0..i1
    if (r0 == r1 && i0 == i1) {
        free(u);
        return true;
    }
    while (r0 < r1 && t->c[r0].flags & PT_ADDED && i0 < i1 && u[i0] == ' ') r0++, i0++;
    // the letter whose looks the new ones get, and where they start
    int ref = -1, anchor = -1;
    bool behind = false;
    for (int i = r0; i < r1 && anchor < 0; i++)
        if (t->c[i].op >= 0) anchor = ref = i;
    if (anchor < 0) {
        for (int i = r0 - 1; i >= l->a && anchor < 0; i--)
            if (t->c[i].op >= 0) anchor = ref = i, behind = true;
        for (int i = r1; i < l->a + l->n && anchor < 0; i++)
            if (t->c[i].op >= 0) anchor = ref = i;
    }
    if (anchor < 0) return free(u), snprintf(err, nerr, "This text cannot be changed"), false;
    // the commands that have to be written again: those of the letters from the first change to the end of the line
    int *want = malloc((l->n + 1) * sizeof(int)), nw = 0;
    if (!want) abort();
    for (int i = MIN(anchor, r0); i < l->a + l->n; i++) {
        bool in = t->c[i].op < 0;
        for (int k = 0; k < nw; k++) in |= want[k] == t->c[i].op;
        if (!in) want[nw++] = t->c[i].op;
    }
    struct collect c = { .want = want, .nwant = nw, .last = -1 };
    struct prhook hook = { .arg = &c, .glyph = c_glyph, .op = c_op };
    struct prjob *j = pr_begin(d, t->page, 1, 0, PR_BLANK, &hook);
    pr_rows(j, 0, pr_h(j), NULL, 0), pr_end(j);
    struct rop *ro = NULL;
    struct rglyph *rg = NULL;
    for (int i = 0; i < c.nop; i++)
        for (int k = 0; k < c.op[i].ng; k++)
            if (c.op[i].op == t->c[ref].op && c.op[i].g[k].at == t->c[ref].at) ro = &c.op[i], rg = &c.op[i].g[k];
    bool ok = false;
    struct typed ty = { 0 };
    struct ntext nt = { 0 };
    int other = 0;  // a font of our own, its object
    if (!rg || rg->font->vertical) {
        snprintf(err, nerr, "This text cannot be changed");
        goto done;
    }
    // codes for the new letters
    int k = i1 - i0;
    ty.b = malloc(k * 4 + 1), ty.l = malloc((k + 1) * sizeof(*ty.l));
    if (!ty.b || !ty.l) abort();
    bool all = true;
    int nb = 0;
    for (int i = 0; i < k; i++) {
        int m = pf_code(rg->font, u[i0 + i], ty.b + nb);
        if (!m && u[i0 + i] == 0x2019) m = pf_code(rg->font, '\'', ty.b + nb);
        if (!m && u[i0 + i] == '\'') m = pf_code(rg->font, 0x2019, ty.b + nb);
        if (!m && u[i0 + i] == 0xA0) m = pf_code(rg->font, ' ', ty.b + nb);
        u32 code = m == 2 ? ty.b[nb] << 8 | ty.b[nb + 1] : ty.b[nb];
        bool space = u[i0 + i] == ' ' || u[i0 + i] == 0xA0;
        if (!m && !space) {
            all = false;
            break;
        }
        ty.l[i].a = nb, ty.l[i].n = m, nb += m;
        ty.l[i].adv = m ? pf_width(rg->font, code, code) + rg->gap + (m == 1 && ty.b[nb - 1] == 32 ? rg->word : 0)
                        : .27f + rg->gap;
    }
    if (!all) {  // one of the fonts that every program has
        if (c.lost || !*ro->font) {
            snprintf(err, nerr, "The font of this text does not have these letters");
            goto done;
        }
        char *part = calloc(k * 4 + 1, 1), *w = part;
        if (!part) abort();
        for (int i = 0; i < k; i++) w += utf8_put(w, u[i0 + i]);
        const struct pfont *f = rg->font;
        nt_begin(&nt, d,
            f->mono        ? "Courier"
                : f->serif ? "Times-Roman"
                           : "Helvetica",
            f->bold, f->italic),
            nt_scan(&nt, part), nt_ready(&nt);
        nb = nt_code(&nt, part, ty.b, k * 4);
        k = nb;
        for (int i = 0; i < k; i++)
            ty.l[i].a = i, ty.l[i].n = 1, ty.l[i].adv = nt.w[ty.b[i]] + rg->gap + (ty.b[i] == 32 ? rg->word : 0);
        free(part);
        bool used[256] = { 0 };
        for (int i = 0; i < nb; i++) used[ty.b[i]] = true;
        other = font_of(e, src, &nt, used);
    }
    ty.n = k;
    for (int i = 0; i < k; i++) ty.adv += ty.l[i].adv;
    float full = hypotf(rg->dx, rg->dy),
          em = fabsf(rg->adv) > 1e-4f ? full / fabsf(rg->adv) : t->c[ref].size;  // on the page, 1 = size of the font
    float wide = ty.adv * em, gone = 0;
    if (r1 > r0) {
        const struct pch *x = &t->c[r0], *y = &t->c[r1 - 1];
        gone = (y->x - x->x) * l->ux + (y->y - x->y) * l->uy + y->w;
        if (r1 < l->a + l->n && t->c[r1].op >= 0) {  // together with the extra room before the next letter
            float next = (t->c[r1].x - x->x) * l->ux + (t->c[r1].y - x->y) * l->uy;
            if (next > gone - .01f && next < gone + rg->gap * em + .5f) gone = next;
        }
    }
    float shift = wide - gone;
    if (behind && r1 < l->a + l->n && !(t->c[r1].flags & PT_ADDED) && r0 == r1) shift = wide;
    // the new text of all commands
    struct flow *f = pr_contents(d, pe_dict(e, page));
    struct text all_ = { 0 };
    u8 buf[4096];
    for (int m; (m = f->read(f, buf, sizeof(buf))) > 0;) tx_add(&all_, buf, m);
    flow_close(f);
    struct text o = { 0 };
    i64 at = 0;
    for (int i = 0; i < c.nop; i++) {
        struct rop *r = &c.op[i];
        if (r->from < 0 || r->to > (i64)all_.n) r->from = MAX(r->from, 0), r->to = MIN(r->to, (i64)all_.n);
        tx_add(&o, all_.s + at, r->from - at);
        at = r->to;
        struct out w = { 0 };
        tx_f(&o, "\n");
        if (!strcmp(r->key, "'")) tx_f(&o, "T*\n");
        if (!strcmp(r->key, "\"")) tx_num(&o, r->aw), tx_f(&o, " Tw "), tx_num(&o, r->ac), tx_f(&o, " Tc T*\n");
        double disp = 0;  // how far the pen is from where it was at this letter, in thousandths
        int g = 0;
        for (int q = 0; q < r->nit; q++) {
            if (r->it[q].num) {
                w.num += r->it[q].v;
                continue;
            }
            for (int used = 0; used < r->it[q].n && g < r->ng; g++) {
                const struct rglyph *x = &r->g[g];
                used += MAX(x->nraw, 1);
                int ch = -1;  // the letter of the line
                for (int z = l->a; z < l->a + l->n && ch < 0; z++)
                    if (t->c[z].op == r->op && t->c[z].at == x->at) ch = z;
                float per = fabsf(x->adv) > 1e-4f ? hypotf(x->dx, x->dy) / fabsf(x->adv) : em;
                double unit = per > 0 ? 1000 / per : 0;
                bool hide = ch >= r0 && ch < r1, here = ch == anchor && ch >= 0;
                for (int turn = 0; turn < 2; turn++) {
                    if (turn == (behind ? 1 : 0) && here) {
                        double want_ = 0;
                        w.num -= want_ - disp, disp = want_;
                        if (other) {
                            o_shut(&w);
                            tx_f(&w.t, "/VxT%d ", other), tx_num(&w.t, r->size), tx_f(&w.t, " Tf\n");
                        }
                        for (int z = 0; z < ty.n; z++) {
                            if (ty.l[z].n) o_code(&w, ty.b + ty.l[z].a, ty.l[z].n);
                            else w.num -= ty.l[z].adv * 1000;
                            disp += ty.l[z].adv * 1000;
                        }
                        if (other)
                            o_shut(&w), tx_name(&w.t, r->font), tx_f(&w.t, " "), tx_num(&w.t, r->size),
                                tx_f(&w.t, " Tf\n");
                    }
                    if (turn == (behind ? 0 : 1)) {
                        if (hide) disp -= x->adv * 1000;
                        else {
                            double want_ = ch >= r1 ? shift * unit : 0;
                            w.num -= want_ - disp, disp = want_;
                            o_code(&w, x->raw, x->nraw);
                        }
                    }
                }
            }
        }
        w.num += disp;  // what follows starts where it did
        o_shut(&w);
        if (w.t.n) tx_add(&o, w.t.s, w.t.n);
        free(w.t.s);
    }
    tx_add(&o, all_.s + at, all_.n - at);
    // the page gets it as one part
    size_t z = 0;
    u8 *pack = tdefl_compress_mem_to_heap(o.s, o.n, &z, TDEFL_WRITE_ZLIB_HEADER | 300);
    char cr[24], name[24], val[24];
    struct text pt = { 0 }, rs = { 0 };
    int num = pack ? pe_new(e, src, "<</Filter/FlateDecode>>", 23, pack, z) : pe_new(e, src, "<<>>", 4, o.s, o.n);
    snprintf(cr, sizeof(cr), "%d 0 R", num);
    if (other) {
        snprintf(name, sizeof(name), "VxT%d", other), snprintf(val, sizeof(val), "%d 0 R", other);
        page_res(e, page, (const char *const[]){ "Font", name, val }, 1, &rs);
    }
    pd_with(&pt, pe_dict(e, page), other ? 2 : 1, (const char *const[]){ "Contents", cr, "Resources", rs.s });
    pe_put(e, src, e->pg[page].num, pt.s, pt.n, NULL, 0);
    mz_free(pack), free(pt.s), free(rs.s), free(o.s), free(all_.s);
    ok = true;
done:
    if (nt.obj) nt_end(&nt);
    free(ty.b), free(ty.l), free(want), free(u), c_free(&c);
    return ok;
}
