// SPDX-License-Identifier: GPL-3.0-or-later
// Table of contents, links, names of pages and attached files of PDF files, see pdfnav.h
#include "pdfnav.h"
#include "pdfpaint.h"

static char *words(const struct obj *o) {  // malloc'ed, NULL when there are none
    if (o->t != O_STR || !o->n) return NULL;
    char *s = malloc(o->n * 3 + 4), *w = s;
    if (!s) abort();
    pd_str(o, s, o->n * 3 + 4);
    for (char *p = s; *p; p++) {  // one line
        if ((u8)*p <= 32) *p = ' ';
        if (*p == ' ' && (w == s || w[-1] == ' ')) continue;
        *w++ = *p;
    }
    while (w > s && w[-1] == ' ') w--;
    *w = 0;
    return *s ? s : (free(s), NULL);
}

void pd_matrix(const struct pdpage *p, float *m) {
    static const float T[4][4] = { { 1, 0, 0, 1 }, { 0, 1, -1, 0 }, { -1, 0, 0, -1 }, { 0, -1, 1, 0 } };
    int q = (p->turn / 90) & 3;
    float w = p->x1 - p->x0, h = p->y1 - p->y0, k = (q & 1 ? h : w) > 0 ? p->w / (q & 1 ? h : w) : 1;
    mat_mul(m, (float[]){ k, 0, 0, -k, -p->x0 * k, p->y1 * k },
        (float[]){ T[q][0], T[q][1], T[q][2], T[q][3],
            q == 1       ? h * k
                : q == 2 ? w * k
                         : 0,
            q == 2       ? h * k
                : q == 3 ? w * k
                         : 0 });
}

// ---- where something leads
// -----------------------------------------------------------------------------------------------
static const struct obj *in_tree(struct pdfin *d, const struct obj *t, const struct obj *key, int deep, int *left) {
    const struct obj *names = pd_get(d, t, "Names"), *kids = pd_get(d, t, "Kids"), *lim = pd_get(d, t, "Limits");
    if (deep > 30 || --*left < 0) return NULL;
#define CMP(a, b) (memcmp((a)->s, (b)->s, MIN((a)->n, (b)->n)) ?: (a)->n - (b)->n)
    if (lim->t == O_ARR && lim->n == 2) {
        const struct obj *a = pd_at(d, lim, 0), *z = pd_at(d, lim, 1);
        if (a->t == O_STR && z->t == O_STR && (CMP(key, a) < 0 || CMP(key, z) > 0)) return NULL;
    }
    for (int i = 0; names->t == O_ARR && i + 1 < names->n; i += 2) {
        const struct obj *k = pd_at(d, names, i);
        if (k->t == O_STR && k->n == key->n && !memcmp(k->s, key->s, k->n)) return pd_at(d, names, i + 1);
    }
    for (int i = 0; kids->t == O_ARR && i < kids->n; i++) {
        const struct obj *v = in_tree(d, pd_at(d, kids, i), key, deep + 1, left);
        if (v) return v;
    }
    return NULL;
}

bool pd_dest(struct pdfin *d, const struct obj *o, struct pplace *p) {
    const struct obj *root = pd_get(d, &d->trailer, "Root");
    *p = (struct pplace){ -1, -1, -1 };
    o = pd_real(d, o);
    if (o->t == O_NAME || o->t == O_STR) {  // it has a name
        struct obj key = *o;
        if (o->t == O_NAME) key.t = O_STR, key.n = strlen(o->s);
        char s[256];
        snprintf(s, sizeof(s), "%.*s", MIN(key.n, 255), key.s);
        const struct obj *v = pd_get(d, pd_get(d, root, "Dests"), s);
        int left = 5000;
        if (v->t == O_NULL) v = in_tree(d, pd_get(d, pd_get(d, root, "Names"), "Dests"), &key, 0, &left);
        if (!v) return false;
        o = v;
    }
    if (o->t == O_DICT) o = pd_get(d, o, "D");
    if (o->t != O_ARR || !o->n) return false;
    if (o->a[0].t == O_REF) p->page = pd_page_of(d, o->a[0].ref);
    else if (o->a[0].t == O_NUM) p->page = pd_int(&o->a[0], -1);
    struct pdpage g;
    if (p->page < 0 || p->page >= d->npage || !pd_page(d, p->page, &g)) return p->page = -1, false;
    const char *how = pd_name(pd_at(d, o, 1));
    float m[6], x = g.x0, y = g.y1;
    bool to = false;
#define V(i) pd_at(d, o, i)
    if (!strcmp(how, "XYZ")) x = pd_num(V(2), x), to = V(3)->t == O_NUM, y = pd_num(V(3), y);
    else if (!strcmp(how, "FitH") || !strcmp(how, "FitBH")) to = V(2)->t == O_NUM, y = pd_num(V(2), y);
    else if (!strcmp(how, "FitR")) x = pd_num(V(2), x), to = true, y = pd_num(V(5), y);
#undef V
    if (to) {
        pd_matrix(&g, m), mat_pt(m, x, y, &p->x, &p->y);
        p->x = clampf(p->x, 0, g.w), p->y = clampf(p->y, 0, g.h);
    }
    return true;
}

static void leads(struct pdfin *d, const struct obj *o, int page, struct pplace *to,
    char **url) {  // of a link or a line of the contents
    const struct obj *a = pd_get(d, o, "A"), *t = pd_get(d, o, "Dest");
    const char *s = pd_name(pd_get(d, a, "S"));
    *to = (struct pplace){ -1, -1, -1 };
    if (t->t != O_NULL) pd_dest(d, t, to);
    else if (!strcmp(s, "GoTo")) pd_dest(d, pd_get(d, a, "D"), to);
    else if (!strcmp(s, "URI")) *url = words(pd_get(d, a, "URI"));
    else if (!strcmp(s, "Named")) {
        const char *n = pd_name(pd_get(d, a, "N"));
        int k = !strcmp(n, "NextPage") ? page + 1
            : !strcmp(n, "PrevPage")   ? page - 1
            : !strcmp(n, "FirstPage")  ? 0
            : !strcmp(n, "LastPage")   ? d->npage - 1
                                       : -1;
        if (k >= 0 && k < d->npage) to->page = k;
    }
}

// ---- the table of contents
// ------------------------------------------------------------------------------------------------
int pd_outline(struct pdfin *d, struct pmark **list) {
    enum { DEEP = 24, MOST = 30000 };
    struct pmark *l = NULL;
    int n = 0, level = 0, up[DEEP];
    u8 *seen = calloc(d->nx + 1, 1);
    if (!seen) abort();
    const struct obj *o = pd_get(d, pd_get(d, &d->trailer, "Root"), "Outlines");
    for (int num = pd_raw(o, "First")->t == O_REF ? pd_raw(o, "First")->ref : 0; n < MOST;) {
        if (num <= 0 || num > d->nx || seen[num]) {  // no more here: back to the line above
            if (!level) break;
            o = pd_load(d, up[--level]), num = pd_raw(o, "Next")->t == O_REF ? pd_raw(o, "Next")->ref : 0;
            continue;
        }
        seen[num] = 1;
        o = pd_load(d, num);
        if (o->t != O_DICT) {
            num = 0;
            continue;
        }
        if (n % 64 == 0 && !(l = realloc(l, (n + 64) * sizeof(*l)))) abort();
        struct pmark *m = &l[n++];
        memset(m, 0, sizeof(*m));
        m->title = words(pd_get(d, o, "Title")) ?: strdup("…"), m->level = level;
        int f = pd_int(pd_get(d, o, "F"), 0);
        m->italic = f & 1, m->bold = f & 2, m->open = pd_int(pd_get(d, o, "Count"), 0) >= 0;
        leads(d, o, 0, &m->to, &m->url);
        o = pd_load(d, num);
        const struct obj *kid = pd_raw(o, "First");
        m->kids = kid->t == O_REF && kid->ref > 0 && kid->ref <= d->nx && !seen[kid->ref];
        if (m->kids && level < DEEP) up[level++] = num, num = kid->ref;
        else num = pd_raw(o, "Next")->t == O_REF ? pd_raw(o, "Next")->ref : 0;
        if (d->work.all > 400000) pd_trim(d);
    }
    free(seen);
    *list = l;
    return n;
}

void pd_marks_free(struct pmark *l, int n) {
    for (int i = 0; i < n; i++) free(l[i].title), free(l[i].url);
    free(l);
}

int pd_links(struct pdfin *d, int page, struct plink **list) {
    struct pdpage g;
    struct plink *l = NULL;
    int n = 0;
    *list = NULL;
    if (!pd_page(d, page, &g)) return 0;
    const struct obj *an = pd_get(d, g.dict, "Annots");
    for (int i = 0; an->t == O_ARR && i < an->n && n < 4000; i++) {
        const struct obj *a = pd_at(d, an, i);
        if (!pd_is(pd_get(d, a, "Subtype"), "Link") || pd_int(pd_get(d, a, "F"), 0) & 2) continue;
        struct plink k = { 0 };
        float v[4] = { 0 };
        if (pd_floats(d, pd_get(d, a, "Rect"), v, 4) < 4) continue;
        k.r[0] = MIN(v[0], v[2]), k.r[1] = MIN(v[1], v[3]), k.r[2] = MAX(v[0], v[2]), k.r[3] = MAX(v[1], v[3]);
        leads(d, a, page, &k.to, &k.url);
        if (k.to.page < 0 && !k.url) continue;
        if (n % 64 == 0 && !(l = realloc(l, (n + 64) * sizeof(*l)))) abort();
        l[n++] = k;
    }
    *list = l;
    return n;
}

void pd_links_free(struct plink *l, int n) {
    for (int i = 0; i < n; i++) free(l[i].url);
    free(l);
}

// ---- names of pages: i, ii, iii, 1, 2, A-1
// --------------------------------------------------------------------------------
static void label_tree(struct pdfin *d, const struct obj *t, struct plabel **l, int *n, int deep) {
    const struct obj *nums = pd_get(d, t, "Nums"), *kids = pd_get(d, t, "Kids");
    for (int i = 0; nums->t == O_ARR && i + 1 < nums->n && *n < 2000; i += 2) {
        const struct obj *v = pd_at(d, nums, i + 1);
        if (*n % 16 == 0 && !(*l = realloc(*l, (*n + 16) * sizeof(**l)))) abort();
        struct plabel *p = &(*l)[(*n)++];
        memset(p, 0, sizeof(*p));
        p->from = pd_int(pd_at(d, nums, i), 0), p->start = MAX(1, pd_int(pd_get(d, v, "St"), 1)),
        p->style = *pd_name(pd_get(d, v, "S"));
        pd_str(pd_get(d, v, "P"), p->before, sizeof(p->before));
    }
    for (int i = 0; deep < 20 && kids->t == O_ARR && i < kids->n && *n < 2000; i++)
        label_tree(d, pd_at(d, kids, i), l, n, deep + 1);
}

int pd_labels(struct pdfin *d, struct plabel **l) {
    int n = 0;
    *l = NULL;
    label_tree(d, pd_get(d, pd_get(d, &d->trailer, "Root"), "PageLabels"), l, &n, 0);
    if (n == 1 && (*l)->style == 'D' && (*l)->start == 1 && !*(*l)->before && !(*l)->from) free(*l), *l = NULL, n = 0;
    return n;
}

void pd_label(const struct plabel *l, int n, int page, char *b, int size) {
    const struct plabel *p = NULL;
    for (int i = 0; i < n; i++)
        if (l[i].from <= page && (!p || l[i].from >= p->from)) p = &l[i];
    if (!p) {
        snprintf(b, size, "%d", page + 1);
        return;
    }
    int v = page - p->from + p->start;
    char s[64] = "";
    if (p->style == 'D') snprintf(s, sizeof(s), "%d", v);
    else if (p->style == 'r' || p->style == 'R') {
        static const struct {
            int v;
            const char *s;
        } R_[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" },
            { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
        for (int i = 0, k = v % 4000; i < LEN(R_); i++)
            while (k >= R_[i].v && strlen(s) < 40) k -= R_[i].v, strcat(s, R_[i].s);
        if (p->style == 'R')
            for (char *q = s; *q; q++) *q = toupper((u8)*q);
    } else if (p->style == 'a' || p->style == 'A') {
        int k = MIN((v - 1) / 26 + 1, 20);
        for (int i = 0; i < k; i++) s[i] = p->style + (v - 1) % 26;
        s[k] = 0;
    }
    snprintf(b, size, "%s%s", p->before, s);
    if (!*b) snprintf(b, size, "%d", page + 1);
}

// ---- attached files
// -----------------------------------------------------------------------------------------------------------
static void file_add(struct pdfin *d, const struct obj *spec, struct pfile **l, int *n) {
    const struct obj *ef = pd_get(d, spec, "EF"),
                     *s = pd_raw(ef, "UF")->t == O_REF ? pd_raw(ef, "UF") : pd_raw(ef, "F");
    if (s->t != O_REF || *n >= 1000) return;
    for (int i = 0; i < *n; i++)
        if ((*l)[i].num == s->ref) return;
    int num = s->ref;
    char *name = words(pd_get(d, spec, "UF")) ?: words(pd_get(d, spec, "F")) ?: strdup("attachment");
    for (char *p; (p = strpbrk(name, "/\\"));) memmove(name, p + 1, strlen(p));
    const struct obj *f = pd_load(d, num);
    if (f->t != O_STREAM || !*name || *name == '.') {
        free(name);
        return;
    }
    if (*n % 16 == 0 && !(*l = realloc(*l, (*n + 16) * sizeof(**l)))) abort();
    (*l)[(*n)++] =
        (struct pfile){ name, num, (i64)pd_num(pd_get(d, pd_get(d, f, "Params"), "Size"), (double)f->st->len) };
}

static void file_tree(struct pdfin *d, const struct obj *t, struct pfile **l, int *n, int deep) {
    const struct obj *names = pd_get(d, t, "Names"), *kids = pd_get(d, t, "Kids");
    for (int i = 0; names->t == O_ARR && i + 1 < names->n; i += 2) file_add(d, pd_at(d, names, i + 1), l, n);
    for (int i = 0; deep < 20 && kids->t == O_ARR && i < kids->n; i++) file_tree(d, pd_at(d, kids, i), l, n, deep + 1);
}

int pd_files(struct pdfin *d, struct pfile **l) {
    int n = 0;
    *l = NULL;
    file_tree(d, pd_get(d, pd_get(d, pd_get(d, &d->trailer, "Root"), "Names"), "EmbeddedFiles"), l, &n, 0);
    for (int i = 0; i < d->npage && i < 500 && n < 1000; i++) {  // and those that hang on a page
        const struct obj *an = pd_get(d, pd_load(d, d->page[i]), "Annots");
        for (int k = 0; an->t == O_ARR && k < an->n && k < 2000; k++) {
            const struct obj *a = pd_at(d, an, k);
            if (pd_is(pd_get(d, a, "Subtype"), "FileAttachment")) file_add(d, pd_get(d, a, "FS"), l, &n);
        }
        if (d->work.all > 400000) pd_trim(d);
    }
    return n;
}

void pd_files_free(struct pfile *l, int n) {
    for (int i = 0; i < n; i++) free(l[i].name);
    free(l);
}
