// SPDX-License-Identifier: GPL-3.0-or-later
#include "edit.h"
#include "web.h"
#include <regex.h>

// ---- buffer -------------------------------------------------------------------------------------
static void mv(void *d, const void *s, size_t n) {
    if (n) memmove(d, s, n);
}  // the text of an empty line is NULL

static int cmp(struct pos a, struct pos b) { return a.l != b.l ? (a.l < b.l ? -1 : 1) : a.c < b.c ? -1 : a.c > b.c; }
static struct pos lo(const struct caret *c) { return cmp(c->p, c->a) < 0 ? c->p : c->a; }
static struct pos hi(const struct caret *c) { return cmp(c->p, c->a) < 0 ? c->a : c->p; }
static bool has_sel(const struct caret *c) { return cmp(c->p, c->a) != 0; }

static struct pos clip(struct edit *e, struct pos p) {
    p.l = CLAMP(p.l, 0, e->nl - 1);
    p.c = CLAMP(p.c, 0, e->ln[p.l].n);
    while (p.c > 0 && p.c < e->ln[p.l].n && ((u8)e->ln[p.l].s[p.c] & 0xC0) == 0x80) p.c--;
    return p;
}

static void room(struct eline *l, int n) {
    if (n > l->cap) {
        l->cap = n + n / 4 + 16;
        l->s = realloc(l->s, l->cap);
    }
}

static void lines_gap(struct edit *e, int at, int k) {  // k empty lines before line at
    if (e->nl + k > e->capl) {
        e->capl = (e->nl + k) * 3 / 2 + 64;
        e->ln = realloc(e->ln, e->capl * sizeof(*e->ln));
    }
    mv(&e->ln[at + k], &e->ln[at], (e->nl - at) * sizeof(*e->ln));
    memset(&e->ln[at], 0, k * sizeof(*e->ln));
    e->nl += k;
}

static struct pos end_of(struct pos at, const char *s, int n) {
    for (int i = 0; i < n; i++)
        if (s[i] == '\n') {
            at.l++;
            at.c = 0;
        } else at.c++;
    return at;
}

static void raw_insert(struct edit *e, struct pos at, const char *s, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) k += s[i] == '\n';
    struct eline *l = &e->ln[at.l];
    l->rows = 0;
    if (!k) {
        room(l, l->n + n);
        mv(l->s + at.c + n, l->s + at.c, l->n - at.c);
        mv(l->s + at.c, s, n);
        l->n += n;
        return;
    }
    lines_gap(e, at.l + 1, k);
    l = &e->ln[at.l];
    int tail = l->n - at.c, first = strcspn(s, "\n");
    struct eline *z = &e->ln[at.l + k];
    const char *last = s + n;
    while (last[-1] != '\n') last--;
    int zl = s + n - last;
    room(z, zl + tail);
    mv(z->s, last, zl);
    if (tail) mv(z->s + zl, l->s + at.c, tail);
    z->n = zl + tail;
    room(l, at.c + first);
    mv(l->s + at.c, s, first);
    l->n = at.c + first;
    const char *p = s + first + 1;
    for (int i = 1; i < k; i++) {
        int m = strcspn(p, "\n");
        struct eline *q = &e->ln[at.l + i];
        room(q, m);
        mv(q->s, p, m);
        q->n = m;
        p += m + 1;
    }
}

static void raw_delete(struct edit *e, struct pos a, struct pos b) {
    struct eline *x = &e->ln[a.l], *y = &e->ln[b.l];
    x->rows = 0;
    if (a.l == b.l) {
        mv(x->s + a.c, x->s + b.c, x->n - b.c);
        x->n -= b.c - a.c;
        return;
    }
    int tail = y->n - b.c;
    room(x, a.c + tail);
    if (tail) mv(x->s + a.c, y->s + b.c, tail);
    x->n = a.c + tail;
    for (int i = a.l + 1; i <= b.l; i++) free(e->ln[i].s);
    mv(&e->ln[a.l + 1], &e->ln[b.l + 1], (e->nl - b.l - 1) * sizeof(*e->ln));
    e->nl -= b.l - a.l;
}

static char *range(struct edit *e, struct pos a, struct pos b, int *len) {
    size_t n = 0;
    for (int i = a.l; i <= b.l; i++) n += e->ln[i].n + 1;
    char *o = malloc(n + 1);
    int k = 0;
    for (int i = a.l; i <= b.l; i++) {
        int x = i == a.l ? a.c : 0, y = i == b.l ? b.c : e->ln[i].n;
        if (y > x) mv(o + k, e->ln[i].s + x, y - x);
        k += MAX(y - x, 0);
        if (i < b.l) o[k++] = '\n';
    }
    o[k] = 0;
    if (len) *len = k;
    return o;
}

static struct pos shift(struct pos p, struct pos a, struct pos b, struct pos end) {
    if (cmp(p, a) <= 0) return p;
    if (cmp(p, b) < 0) return a;
    if (p.l == b.l) return (struct pos){ end.l, end.c + p.c - b.c };
    return (struct pos){ p.l + end.l - b.l, p.c };
}

static void uop_free(struct edit *e, struct uop *u) {
    e->umem -= u->nd + u->ni;
    free(u->del);
    free(u->ins);
    free(u->cs);
}

// replaces a..b, moves everything that comes after it
static struct pos apply(struct edit *e, struct pos a, struct pos b, const char *s, int n) {
    struct pos end = end_of(a, s, n);
    if (cmp(a, b)) raw_delete(e, a, b);
    if (n) raw_insert(e, a, s, n);
    for (int i = 0; i < e->nc; i++) {
        e->c[i].p = shift(e->c[i].p, a, b, end);
        e->c[i].a = shift(e->c[i].a, a, b, end);
    }
    for (int i = 0; i < e->ndg; i++)
        if (e->dg[i].l > a.l) e->dg[i].l = MAX(a.l, e->dg[i].l + end.l - b.l);
    e->hl_ok = MIN(e->hl_ok, a.l + 1);
    e->rev++;
    return end;
}

// the same kind of small change is undone together
static void group(struct edit *e, int kind) {
    double t = now_s();
    if (kind && kind == e->kind && t - e->last < 1.5) {
        e->last = t;
        return;
    }
    e->grp++;
    e->kind = kind;
    e->last = t;
}

static struct pos change(struct edit *e, struct pos a, struct pos b, const char *s, int n) {
    while (e->nu > e->at) uop_free(e, &e->u[--e->nu]);
    if (e->saved > e->nu) e->saved = -1;
    if (e->nu == e->capu) e->u = realloc(e->u, (e->capu = e->capu * 2 + 64) * sizeof(*e->u));
    struct uop *u = &e->u[e->nu];
    *u = (struct uop){ .at = a, .grp = e->grp };
    u->del = range(e, a, b, &u->nd);
    u->ins = malloc(n + 1);
    mv(u->ins, s, n);
    u->ins[n] = 0;
    u->ni = n;
    e->umem += u->nd + n;
    if (!e->nu || e->u[e->nu - 1].grp != e->grp) {
        u->cs = malloc(e->nc * sizeof(*u->cs));
        mv(u->cs, e->c, e->nc * sizeof(*u->cs));
        u->ncs = e->nc;
    }
    e->at = ++e->nu;
    if (e->umem > 96u << 20 && e->nu > 200) {
        for (int i = 0; i < 100; i++) uop_free(e, &e->u[i]);
        mv(e->u, e->u + 100, (e->nu -= 100) * sizeof(*e->u));
        e->at = e->nu;
        e->saved = MAX(e->saved - 100, -1);
    }
    return apply(e, a, b, s, n);
}

void ed_undo(struct edit *e, bool redo) {
    e->kind = 0;
    if (redo ? e->at >= e->nu : e->at <= 0) return;
    u32 g = e->u[redo ? e->at : e->at - 1].grp;
    struct pos z = { 0, 0 };
    if (redo) {
        while (e->at < e->nu && e->u[e->at].grp == g) {
            struct uop *u = &e->u[e->at++];
            z = apply(e, u->at, end_of(u->at, u->del, u->nd), u->ins, u->ni);
        }
        e->nc = 1;
        e->c[0] = (struct caret){ z, z, -1 };
    } else
        while (e->at > 0 && e->u[e->at - 1].grp == g) {
            struct uop *u = &e->u[--e->at];
            apply(e, u->at, end_of(u->at, u->ins, u->ni), u->del, u->nd);
            if (u->cs) {
                mv(e->c, u->cs, u->ncs * sizeof(*u->cs));
                e->nc = u->ncs;
            }
        }
    e->reveal = true;
}

static void wipe(struct edit *e) {
    for (int i = 0; i < e->nl; i++) free(e->ln[i].s);
    e->nl = 0;
    while (e->nu) uop_free(e, &e->u[--e->nu]);
    e->at = e->saved = 0;
}

void ed_init(struct edit *e) {
    memset(e, 0, sizeof(*e));
    e->lang = &langs[0];
    e->font = F_MONO;
    e->tab = 4;
    e->spaces = e->nums = e->code = e->complete = true;
    e->nc = 1;
    ed_set(e, "", 0);
}

void ed_free(struct edit *e) {
    wipe(e);
    free(e->ln);
    free(e->u);
    free(e->dg);
    memset(e, 0, sizeof(*e));
}

void ed_set(struct edit *e, const char *s, size_t n) {
    wipe(e);
    size_t k = 1;
    for (size_t i = 0; i < n; i++) k += s[i] == '\n';
    if ((int)k > e->capl) {
        e->capl = k + 64;
        e->ln = realloc(e->ln, e->capl * sizeof(*e->ln));
    }
    memset(e->ln, 0, k * sizeof(*e->ln));
    e->crlf = false;
    const char *p = s, *z = s + n;
    for (size_t i = 0; i < k; i++) {
        const char *q = memchr(p, '\n', z - p);
        int m = (q ? q : z) - p;
        if (q && m && p[m - 1] == '\r') {
            m--;
            e->crlf = true;
        }
        struct eline *l = &e->ln[i];
        if (m) {
            l->s = malloc(m);
            mv(l->s, p, m);
            l->n = l->cap = m;
        }
        p = q ? q + 1 : z;
    }
    e->nl = k;
    e->nc = 1;
    memset(e->c, 0, sizeof(e->c));
    e->hl_ok = 1;
    e->rev++;
    e->sc = (struct scroll){ 0 };
    e->sx = 0;
    e->ndg = 0;
}

char *ed_text(struct edit *e, size_t *n) {
    size_t k = 0, m = 0;
    for (int i = 0; i < e->nl; i++) k += e->ln[i].n + 2;
    char *o = malloc(k + 1);
    for (int i = 0; i < e->nl; i++) {
        if (e->ln[i].n) mv(o + m, e->ln[i].s, e->ln[i].n);
        m += e->ln[i].n;
        if (i < e->nl - 1) {
            if (e->crlf) o[m++] = '\r';
            o[m++] = '\n';
        }
    }
    o[m] = 0;
    if (n) *n = m;
    return o;
}

// ---- the letters of a file ----------------------------------------------------------------------
// A file keeps the kind it had: UTF-8 with or without a mark, UTF-16 as from Windows, or one byte for each letter
// (Windows 1252), as older programs wrote it.
static u32 old_letter(u8 b) {
    u32 c = b < 0x80 ? b : cp_char(1252, b);
    return c ? c : b;
}

static char *decoded(char *t, size_t *n, int *kind) {  // takes "t"; NULL: this is no text
    const u8 *s = (const u8 *)t;
    size_t k = 0, len = *n;
    char *o;
    *kind = ENC_UTF8;
    if (len >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) {
        *kind = ENC_MARK;
        *n = len - 3;
        memmove(t, t + 3, *n);
        t[*n] = 0;
        return t;
    }
    if (len >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) {
        bool big = s[0] == 0xFE;
        o = malloc(len / 2 * 3 + 4);
        for (size_t i = 2; i + 1 < len; i += 2) {
            u32 c = s[i + !big] << 8 | s[i + big];
            if (c >> 10 == 0x36 && i + 3 < len) {
                u32 d = s[i + 2 + !big] << 8 | s[i + 2 + big];
                if (d >> 10 == 0x37) c = 0x10000 + ((c & 0x3FF) << 10 | (d & 0x3FF)), i += 2;
            }
            if (!c) {
                free(o);
                free(t);
                return NULL;
            }
            k += utf8_put(o + k, c);
        }
        *kind = big ? ENC_16BE : ENC_16LE;
    } else {
        if (memchr(t, 0, MIN(len, (size_t)65536))) {
            free(t);
            return NULL;
        }
        bool good = false, bad = false;
        for (size_t i = 0; i < len && !good;) {
            u32 c;
            int m = s[i] < 0x80 ? 1 : utf8_get(t + i, &c);
            if (s[i] >= 0x80) *(m > 1 ? &good : &bad) = true;
            i += m;
        }
        if (good || !bad) return t;
        o = malloc(len * 3 + 1);
        for (size_t i = 0; i < len; i++) k += utf8_put(o + k, old_letter(s[i]));
        *kind = ENC_1252;
    }
    o[k] = 0;
    free(t);
    *n = k;
    return o;
}

static char *encoded(char *t, size_t *n, int *kind) {  // takes "t"
    size_t k = 0, len = *n;
    if (*kind == ENC_UTF8) return t;
    char *o = malloc(len * 2 + 4);
    if (*kind == ENC_MARK) {
        memcpy(o, "\xEF\xBB\xBF", k = 3);
        mv(o + k, t, len);
        k += len;
    } else if (*kind == ENC_1252) {
        for (size_t i = 0; i < len;) {
            u32 c;
            int m = utf8_get(t + i, &c), b = c;
            i += MAX(m, 1);
            if (c >= 0x80)
                for (b = 0x80; b < 0x100 && old_letter(b) != c;) b++;
            if (b == 0x100) {  // there is no such letter in it: the file becomes UTF-8
                free(o);
                *kind = ENC_UTF8;
                return t;
            }
            o[k++] = b;
        }
    } else {
        bool big = *kind == ENC_16BE;
        o[!big] = (char)0xFE, o[big] = (char)0xFF;
        k = 2;
        for (size_t i = 0; i < len;) {
            u32 c, w[2];
            int m = utf8_get(t + i, &c), nw = 1;
            i += MAX(m, 1);
            w[0] = c;
            if (c >= 0x10000) w[0] = 0xD800 | (c - 0x10000) >> 10, w[1] = 0xDC00 | (c & 0x3FF), nw = 2;
            for (int j = 0; j < nw; j++, k += 2) o[k + !big] = w[j] >> 8, o[k + big] = w[j];
        }
    }
    free(t);
    *n = k;
    return o;
}

static const char *const ENC_NAME[] = { "UTF-8", "UTF-8 with a mark", "UTF-16", "UTF-16 big endian", "Windows 1252" };

const char *ed_enc(const struct edit *e) { return ENC_NAME[e->enc]; }

void ed_enc_menu(struct ui *u, struct edit *e, const char *id) {
    char t[200];
    for (int i = 0, k = 0; i < LEN(ENC_NAME); i++)
        k += snprintf(t + k, sizeof(t) - k, "%s%s%s", i ? "|" : "", i == e->enc ? "*" : "", ENC_NAME[i]);
    int m = menu(u, id, t);
    if (m < 0 || m == e->enc) return;
    e->enc = m;
    e->saved = -1;  // the file is different now
}

int ed_load(struct edit *e, const char *path) {
    struct stat st;
    if (stat(path, &st)) return -1;
    if (S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    if (st.st_size > 128 << 20) {
        errno = EFBIG;
        return -1;
    }
    size_t n;
    char *t = read_file(path, &n);
    if (!t) return -1;
    int enc;
    t = decoded(t, &n, &enc);
    if (!t) {
        errno = EILSEQ;
        return -1;
    }
    ed_set(e, t, n);
    e->enc = enc;
    free(t);
    int tabs = 0, sp = 0, unit = 0;
    for (int i = 0; i < MIN(e->nl, 2000); i++) {
        struct eline *l = &e->ln[i];
        if (l->n && l->s[0] == '\t') tabs++;
        else if (l->n > 2 && l->s[0] == ' ' && l->s[1] == ' ') {
            sp++;
            int k = 0;
            while (k < l->n && l->s[k] == ' ') k++;
            if (k < l->n && l->s[k] != '*' && (!unit || k < unit)) unit = k;
        }
    }
    e->spaced = sp;
    e->spaces = tabs ? sp > tabs : true;
    if (e->spaces && (unit == 2 || unit == 4 || unit == 8)) e->tab = unit;
    return 0;
}

int ed_save(struct edit *e, const char *path) {
    char real[PATH_MAX];
    if (!realpath(path, real)) snprintf(real, sizeof(real), "%s", path);
    struct stat s;
    bool had = !stat(real, &s);
    size_t n;
    char *t = encoded(ed_text(e, &n), &n, &e->enc);
    int r = write_file(real, t, n);
    free(t);
    if (r) return -1;
    if (had) chmod(real, s.st_mode & 07777);
    e->saved = e->at;
    e->kind = 0;
    return 0;
}

bool ed_dirty(const struct edit *e) { return e->saved != e->at; }

// ---- cursors ------------------------------------------------------------------------------------
static void tidy(struct edit *e) {  // in order, without overlaps
    for (int i = 0; i < e->nc; i++) {
        e->c[i].p = clip(e, e->c[i].p);
        e->c[i].a = clip(e, e->c[i].a);
    }
    for (int i = 1; i < e->nc; i++)
        for (int j = i; j > 0 && cmp(lo(&e->c[j]), lo(&e->c[j - 1])) < 0; j--) {
            struct caret t = e->c[j];
            e->c[j] = e->c[j - 1];
            e->c[j - 1] = t;
        }
    int k = 0;
    for (int i = 1; i < e->nc; i++) {
        struct caret *a = &e->c[k], *b = &e->c[i];
        int d = cmp(lo(b), hi(a));
        if (d < 0 || (d == 0 && (!has_sel(a) || !has_sel(b)))) {
            struct pos l = lo(a), h = cmp(hi(a), hi(b)) > 0 ? hi(a) : hi(b);
            bool fwd = cmp(a->p, a->a) >= 0;
            a->p = fwd ? h : l;
            a->a = fwd ? l : h;
        } else e->c[++k] = *b;
    }
    e->nc = k + 1;
}

static void one(struct edit *e, struct pos p, struct pos a) {
    e->nc = 1;
    e->c[0] = (struct caret){ clip(e, p), clip(e, a), -1 };
}

void ed_goto(struct edit *e, int l, int c) {
    struct pos p = clip(e, (struct pos){ l, c });
    one(e, p, p);
    e->reveal = true;
}

void ed_insert(struct edit *e, const char *s, int n) {
    if (e->ro) return;
    if (n < 0) n = strlen(s);
    for (int i = e->nc - 1; i >= 0; i--) {
        struct pos z = change(e, lo(&e->c[i]), hi(&e->c[i]), s, n);
        e->c[i] = (struct caret){ z, z, -1 };
    }
    tidy(e);
    e->reveal = true;
}

char *ed_sel(struct edit *e) {
    char *o = NULL;
    int n = 0;
    for (int i = 0; i < e->nc; i++)
        if (has_sel(&e->c[i])) {
            int m;
            char *t = range(e, lo(&e->c[i]), hi(&e->c[i]), &m);
            o = realloc(o, n + m + 2);
            if (n) o[n++] = '\n';
            mv(o + n, t, m + 1);
            n += m;
            free(t);
        }
    return o;
}

static int cls(u8 c) { return c == ' ' || c == '\t' ? 0 : isalnum(c) || c == '_' || c >= 128 ? 1 : 2; }

static struct pos step(struct edit *e, struct pos p, int d) {
    struct eline *l = &e->ln[p.l];
    if (d < 0) {
        if (p.c > 0) p.c = utf8_prev(l->s, p.c);
        else if (p.l > 0) {
            p.l--;
            p.c = e->ln[p.l].n;
        }
    } else {
        if (p.c < l->n) {
            u32 cp;
            char b[8] = { 0 };
            mv(b, l->s + p.c, MIN(l->n - p.c, 4));
            p.c += MAX(utf8_get(b, &cp), 1);
            p.c = MIN(p.c, l->n);
        } else if (p.l < e->nl - 1) {
            p.l++;
            p.c = 0;
        }
    }
    return p;
}

static struct pos word(struct edit *e, struct pos p, int d) {
    struct eline *l = &e->ln[p.l];
    if (d < 0) {
        if (!p.c) return step(e, p, -1);
        while (p.c > 0 && !cls(l->s[p.c - 1])) p.c--;
        if (p.c > 0) {
            int k = cls(l->s[p.c - 1]);
            while (p.c > 0 && cls(l->s[p.c - 1]) == k) p.c--;
        }
    } else {
        if (p.c >= l->n) return step(e, p, 1);
        int k = cls(l->s[p.c]);
        while (p.c < l->n && cls(l->s[p.c]) == k) p.c++;
        while (p.c < l->n && !cls(l->s[p.c])) p.c++;
    }
    return p;
}

static void word_at(struct edit *e, struct pos p, struct pos *a, struct pos *b) {
    struct eline *l = &e->ln[p.l];
    *a = *b = p;
    if (!l->n) return;
    int k = cls(l->s[p.c < l->n ? p.c : p.c - 1]);
    if (p.c > 0 && k != 1 && cls(l->s[p.c - 1]) == 1) k = 1;
    while (a->c > 0 && cls(l->s[a->c - 1]) == k) a->c--;
    while (b->c < l->n && cls(l->s[b->c]) == k) b->c++;
}

static int indent_of(struct eline *l) {
    int k = 0;
    while (k < l->n && (l->s[k] == ' ' || l->s[k] == '\t')) k++;
    return k;
}

// ---- search -------------------------------------------------------------------------------------
static bool compiled(struct edit *e, regex_t **re) {
    static regex_t r;
    static char was[260];
    static bool ok, have;
    *re = &r;
    char k[260];
    snprintf(k, sizeof(k), "%d%s", e->f_case, e->find);
    if (have && !strcmp(k, was)) return ok;
    if (have && ok) regfree(&r);
    have = true;
    strcpy(was, k);
    ok = !regcomp(&r, e->find, REG_EXTENDED | (e->f_case ? 0 : REG_ICASE));
    return ok;
}

static int match_in(struct edit *e, int l, int from, int *len) {  // first match at or after byte from
    struct eline *q = &e->ln[l];
    int m = strlen(e->find);
    if (!m) return -1;
    if (e->f_re) {
        regex_t *re;
        if (!compiled(e, &re)) return -1;
        char *t = malloc(q->n + 1);
        if (q->n) mv(t, q->s, q->n);
        t[q->n] = 0;
        regmatch_t g;
        int r = -1;
        while (from <= q->n && !regexec(re, t + from, 1, &g, from ? REG_NOTBOL : 0)) {
            if (g.rm_eo > g.rm_so) {
                r = from + g.rm_so;
                *len = g.rm_eo - g.rm_so;
                break;
            }
            from += g.rm_eo + 1;
        }
        free(t);
        return r;
    }
    for (int i = from; i + m <= q->n; i++) {
        if ((e->f_case ? q->s[i] != e->find[0] : tolower((u8)q->s[i]) != tolower((u8)e->find[0])) ||
            (e->f_case ? memcmp(q->s + i, e->find, m) : strncasecmp(q->s + i, e->find, m)))
            continue;
        if (e->f_word && ((i && cls(q->s[i - 1]) == 1) || (i + m < q->n && cls(q->s[i + m]) == 1))) continue;
        *len = m;
        return i;
    }
    return -1;
}

int ed_find(struct edit *e, int dir, bool start) {
    int n = 0, len = 0;
    struct pos ref = start ? lo(&e->c[0])
        : dir > 0          ? hi(&e->c[0])
                           : lo(&e->c[0]),
               best = { -1, 0 }, first = { -1, 0 }, last = { -1, 0 };
    int bl = 0, fl = 0, ll = 0;
    for (int l = 0; l < e->nl; l++)
        for (int i = 0, k; (k = match_in(e, l, i, &len)) >= 0; i = k + len) {
            struct pos p = { l, k };
            n++;
            if (first.l < 0) {
                first = p;
                fl = len;
            }
            last = p;
            ll = len;
            if (dir > 0 ? best.l < 0 && cmp(p, ref) >= 0 : cmp(p, ref) < 0) {
                best = p;
                bl = len;
            }
        }
    e->f_n = n;
    e->f_rev = e->rev;
    if (!n) return 0;
    if (best.l < 0) {
        best = dir > 0 ? first : last;
        bl = dir > 0 ? fl : ll;
    }
    one(e, (struct pos){ best.l, best.c + bl }, best);
    e->reveal = true;
    return n;
}

int ed_where(struct edit *e) {
    if (!has_sel(&e->c[0]) || !*e->find) return 0;
    int n = 0, len = 0;
    struct pos a = lo(&e->c[0]), b = hi(&e->c[0]);
    for (int l = 0; l <= a.l && l < e->nl; l++)
        for (int i = 0, k; (k = match_in(e, l, i, &len)) >= 0; i = k + len) {
            n++;
            if (l == a.l && k == a.c) return b.l == l && b.c == k + len ? n : 0;
            if (l == a.l && k > a.c) return 0;
        }
    return 0;
}

int ed_replace(struct edit *e, bool all) {
    if (e->ro || !*e->find) return 0;
    int n = 0, len = 0, m = strlen(e->repl);
    if (!all) {
        if (ed_where(e)) {
            e->grp++;
            e->kind = 0;
            ed_insert(e, e->repl, m);
            n = 1;
        }
        ed_find(e, 1, true);
        return n;
    }
    e->grp++;
    e->kind = 0;
    for (int l = 0; l < e->nl; l++)
        for (int i = 0, k; (k = match_in(e, l, i, &len)) >= 0; i = k + m) {
            change(e, (struct pos){ l, k }, (struct pos){ l, k + len }, e->repl, m);
            n++;
        }
    tidy(e);
    ed_find(e, 1, true);
    return n;
}

void ed_diag(struct edit *e, int l, bool warn, const char *msg) {
    if (l < 0) {
        e->ndg = 0;
        return;
    }
    if (e->ndg >= 200) return;
    for (int i = 0; i < e->ndg; i++)
        if (e->dg[i].l == l && (!e->dg[i].warn || warn)) return;
    e->dg = realloc(e->dg, (e->ndg + 1) * sizeof(*e->dg));
    struct diag *d = &e->dg[e->ndg++];
    d->l = MIN(l, e->nl - 1);
    d->warn = warn;
    snprintf(d->msg, sizeof(d->msg), "%s", msg);
}

// ---- commands -----------------------------------------------------------------------------------
static void rows_of(struct edit *e, struct caret *c, int *a, int *b) {
    *a = lo(c).l;
    struct pos h = hi(c);
    *b = h.l > *a && !h.c ? h.l - 1 : h.l;
}

static void indent(struct edit *e, bool out) {
    e->grp++;
    e->kind = 0;
    int done = -1;
    for (int i = 0; i < e->nc; i++) {
        int a, b;
        rows_of(e, &e->c[i], &a, &b);
        for (int l = MAX(a, done + 1); l <= b; l++) {
            struct eline *q = &e->ln[l];
            if (out) {
                int k = 0;
                if (q->n && q->s[0] == '\t') k = 1;
                else
                    while (k < e->tab && k < q->n && q->s[k] == ' ') k++;
                if (k) change(e, (struct pos){ l, 0 }, (struct pos){ l, k }, "", 0);
            } else if (q->n) {
                char t[17];
                memset(t, ' ', 16);
                int k = MIN(e->tab, 16);
                if (!e->spaces) {
                    t[0] = '\t';
                    k = 1;
                }
                struct caret keep = e->c[i];
                change(e, (struct pos){ l, 0 }, (struct pos){ l, 0 }, t, k);
                struct pos *z[2] = { &e->c[i].p, &e->c[i].a }, o[2] = { keep.p, keep.a };
                for (int j = 0; j < 2; j++)
                    if (o[j].l == l && !o[j].c && l == a && has_sel(&keep)) z[j]->c = 0;
            }
        }
        done = b;
    }
    tidy(e);
}

static void comment(struct edit *e) {
    const char *m = e->lang->cm;
    char t[8];
    if (!m && !e->lang->bo) return;
    bool wrap = !m;
    snprintf(t, sizeof(t), "%.*s", (int)strcspn(wrap ? e->lang->bo : m, " "), wrap ? e->lang->bo : m);
    int k = strlen(t);
    bool all = true;
    int ind = 1 << 20;
    for (int i = 0; i < e->nc; i++) {
        int a, b;
        rows_of(e, &e->c[i], &a, &b);
        for (int l = a; l <= b; l++) {
            struct eline *q = &e->ln[l];
            int x = indent_of(q);
            if (x == q->n) continue;
            ind = MIN(ind, x);
            if (q->n - x < k || memcmp(q->s + x, t, k)) all = false;
        }
    }
    if (ind == 1 << 20) return;
    e->grp++;
    e->kind = 0;
    int done = -1;
    for (int i = 0; i < e->nc; i++) {
        int a, b;
        rows_of(e, &e->c[i], &a, &b);
        for (int l = MAX(a, done + 1); l <= b; l++) {
            struct eline *q = &e->ln[l];
            int x = indent_of(q);
            if (x == q->n) continue;
            if (all) {
                int c = k + (x + k < q->n && q->s[x + k] == ' ');
                change(e, (struct pos){ l, x }, (struct pos){ l, x + c }, "", 0);
                if (wrap) {
                    q = &e->ln[l];
                    int z = strlen(e->lang->bc);
                    if (q->n >= z && !memcmp(q->s + q->n - z, e->lang->bc, z)) {
                        int y = q->n - z;
                        if (y && q->s[y - 1] == ' ') y--;
                        change(e, (struct pos){ l, y }, (struct pos){ l, q->n }, "", 0);
                    }
                }
            } else {
                char s[10];
                int c = snprintf(s, sizeof(s), "%s ", t);
                change(e, (struct pos){ l, ind }, (struct pos){ l, ind }, s, c);
                if (wrap) {
                    c = snprintf(s, sizeof(s), " %s", e->lang->bc);
                    int y = e->ln[l].n;
                    change(e, (struct pos){ l, y }, (struct pos){ l, y }, s, c);
                }
            }
        }
        done = b;
    }
    tidy(e);
}

static void move_lines(struct edit *e, int d) {
    int a, b;
    rows_of(e, &e->c[0], &a, &b);
    if (d < 0 ? a == 0 : b >= e->nl - 1) return;
    e->grp++;
    e->kind = 0;
    struct caret k = e->c[0];
    int o = d < 0 ? a - 1 : b + 1, n;
    char *t = range(e, (struct pos){ o, 0 }, (struct pos){ o, e->ln[o].n }, &n);
    char *w = malloc(n + 2);
    if (d < 0) {
        change(e, (struct pos){ o, 0 }, (struct pos){ o + 1, 0 }, "", 0);
        w[0] = '\n';
        mv(w + 1, t, n);
        int l = b - 1;
        change(e, (struct pos){ l, e->ln[l].n }, (struct pos){ l, e->ln[l].n }, w, n + 1);
    } else {
        change(e, (struct pos){ b, e->ln[b].n }, (struct pos){ o, e->ln[o].n }, "", 0);
        mv(w, t, n);
        w[n] = '\n';
        change(e, (struct pos){ a, 0 }, (struct pos){ a, 0 }, w, n + 1);
    }
    free(t);
    free(w);
    k.p.l += d;
    k.a.l += d;
    e->nc = 1;
    e->c[0] = k;
    tidy(e);
    e->reveal = true;
}

static void select_next(struct edit *e) {  // another cursor at the next place with the same text
    struct caret *k = &e->c[e->nc - 1];
    if (!has_sel(k)) {
        struct pos a, b;
        word_at(e, k->p, &a, &b);
        if (cmp(a, b)) {
            k->a = a;
            k->p = b;
            tidy(e);
        }
        return;
    }
    struct pos a = lo(k), b = hi(k);
    if (a.l != b.l || e->nc == LEN(e->c)) return;
    int m = b.c - a.c;
    const char *w = e->ln[a.l].s + a.c;
    for (int i = 0; i <= e->nl; i++) {
        int l = (a.l + i) % e->nl;
        struct eline *q = &e->ln[l];
        for (int c = i ? 0 : b.c; c + m <= q->n; c++) {
            if (memcmp(q->s + c, w, m)) continue;
            for (int j = 0; j < e->nc; j++)
                if (lo(&e->c[j]).l == l && lo(&e->c[j]).c == c) return;
            e->c[e->nc++] = (struct caret){ { l, c + m }, { l, c }, -1 };
            tidy(e);
            e->reveal = true;
            return;
        }
    }
}

static int by_text(const void *a, const void *b) {
    const struct eline *x = a, *y = b;
    int n = MIN(x->n, y->n), r = n ? memcmp(x->s, y->s, n) : 0;
    return r ? r : x->n - y->n;
}

void ed_do(struct ui *u, struct edit *e, int w) {
    (void)u;
    if (e->ro && w != ED_COPY && w != ED_ALL && w != ED_NEXT) return;
    e->kind = 0;
    e->ac.on = false;
    switch (w) {
    case ED_UNDO: ed_undo(e, false); break;
    case ED_REDO: ed_undo(e, true); break;
    case ED_ALL: one(e, (struct pos){ e->nl - 1, 1 << 30 }, (struct pos){ 0, 0 }); break;
    case ED_COMMENT: comment(e); break;
    case ED_UP: move_lines(e, -1); break;
    case ED_DOWN: move_lines(e, 1); break;
    case ED_NEXT: select_next(e); break;
    case ED_INDENT: indent(e, false); break;
    case ED_OUTDENT: indent(e, true); break;
    case ED_COPY:
    case ED_CUT: {
        char *t = ed_sel(e);
        bool line = !t;
        if (line) {
            int l = e->c[0].p.l, n;
            t = range(e, (struct pos){ l, 0 }, (struct pos){ l, e->ln[l].n }, &n);
            t = realloc(t, n + 2);
            t[n] = '\n';
            t[n + 1] = 0;
        }
        clipboard_set(t, -1);
        free(t);
        if (w == ED_CUT) {
            e->grp++;
            if (line) ed_do(u, e, ED_DELLINE);
            else ed_insert(e, "", 0);
        }
        break;
    }
    case ED_PASTE: {
        const char *t = clipboard_text();
        int n = strlen(t);
        if (!n) break;
        char *c = malloc(n + 1);
        int k = 0;
        for (int i = 0; i < n; i++)
            if (t[i] != '\r') c[k++] = t[i];
        e->grp++;
        int lines = 1;
        for (int i = 0; i < k; i++) lines += c[i] == '\n';
        if (e->nc > 1 && lines == e->nc) {
            char *p = c + k;
            for (int i = e->nc - 1; i >= 0; i--) {
                char *q = p;
                while (q > c && q[-1] != '\n') q--;
                struct pos z = change(e, lo(&e->c[i]), hi(&e->c[i]), q, p - q);
                e->c[i] = (struct caret){ z, z, -1 };
                p = q - 1;
            }
            tidy(e);
        } else ed_insert(e, c, k);
        free(c);
        break;
    }
    case ED_DUP: {
        e->grp++;
        for (int i = e->nc - 1; i >= 0; i--) {
            struct caret *c = &e->c[i];
            int n;
            if (has_sel(c)) {
                struct pos b = hi(c), a = lo(c);
                char *t = range(e, a, b, &n);
                struct pos z = change(e, b, b, t, n);
                *c = (struct caret){ z, b, -1 };
                free(t);
            } else {
                struct pos p = c->p;
                char *t = range(e, (struct pos){ p.l, 0 }, (struct pos){ p.l, e->ln[p.l].n }, &n);
                t = realloc(t, n + 2);
                mv(t + 1, t, n + 1);
                t[0] = '\n';
                change(e, (struct pos){ p.l, e->ln[p.l].n }, (struct pos){ p.l, e->ln[p.l].n }, t, n + 1);
                *c = (struct caret){ { p.l + 1, p.c }, { p.l + 1, p.c }, -1 };
                free(t);
            }
        }
        tidy(e);
        e->reveal = true;
        break;
    }
    case ED_DELLINE: {
        e->grp++;
        for (int i = e->nc - 1; i >= 0; i--) {
            int a, b;
            rows_of(e, &e->c[i], &a, &b);
            struct pos x = { a, 0 }, y = { b + 1, 0 };
            if (b == e->nl - 1) {
                y = (struct pos){ b, e->ln[b].n };
                if (a) x = (struct pos){ a - 1, e->ln[a - 1].n };
            }
            struct pos z = change(e, x, y, "", 0);
            e->c[i] = (struct caret){ z, z, -1 };
        }
        tidy(e);
        break;
    }
    case ED_UPPER:
    case ED_LOWER: {
        e->grp++;
        for (int i = 0; i < e->nc; i++)
            if (has_sel(&e->c[i])) {
                int n;
                struct caret k = e->c[i];
                char *t = range(e, lo(&k), hi(&k), &n);
                for (int j = 0; j < n; j++) t[j] = w == ED_UPPER ? toupper((u8)t[j]) : tolower((u8)t[j]);
                change(e, lo(&k), hi(&k), t, n);
                e->c[i] = k;
                free(t);
            }
        break;
    }
    case ED_SORT: {
        int a, b;
        rows_of(e, &e->c[0], &a, &b);
        if (a == b) {
            a = 0;
            b = e->nl - 1;
        }
        struct eline *t = malloc((b - a + 1) * sizeof(*t));
        mv(t, e->ln + a, (b - a + 1) * sizeof(*t));
        qsort(t, b - a + 1, sizeof(*t), by_text);
        size_t n = 0;
        for (int i = 0; i <= b - a; i++) n += t[i].n + 1;
        char *o = malloc(n + 1);
        n = 0;
        for (int i = 0; i <= b - a; i++) {
            if (t[i].n) mv(o + n, t[i].s, t[i].n);
            n += t[i].n;
            if (i < b - a) o[n++] = '\n';
        }
        e->grp++;
        change(e, (struct pos){ a, 0 }, (struct pos){ b, e->ln[b].n }, o, n);
        one(e, (struct pos){ b, 1 << 30 }, (struct pos){ a, 0 });
        free(o);
        free(t);
        break;
    }
    case ED_TRIM: {
        e->grp++;
        for (int l = 0; l < e->nl; l++) {
            struct eline *q = &e->ln[l];
            int n = q->n;
            while (n && (q->s[n - 1] == ' ' || q->s[n - 1] == '\t')) n--;
            if (n < q->n) change(e, (struct pos){ l, n }, (struct pos){ l, q->n }, "", 0);
        }
        tidy(e);
        break;
    }
    }
    e->blink = now_s();
    if (w != ED_ALL && w != ED_COPY) e->reveal = true;
}

// ---- layout: a line is one row, or several when long lines are wrapped --------------------------
static float cw_;
static int cw_font;
static float cw_size;

static float cell(struct edit *e) {
    if (cw_font != e->font || cw_size != e->size || !cw_) {
        cw_font = e->font;
        cw_size = e->size;
        cw_ = text_w(e->font, e->size, "0000000000") / 10;
    }
    return cw_;
}

static float adv(struct edit *e, const char *s, int a, int b, float x) {  // x after bytes a..b when a starts at x
    float cw = cell(e);
    if (e->font == F_MONO) {
        for (int i = a; i < b;) {
            u8 c = s[i];
            if (c == '\t') {
                float t = cw * e->tab;
                x = (floorf(x / t + 0.01f) + 1) * t;
                i++;
            } else if (c < 128) {
                x += cw;
                i++;
            } else {
                u32 cp;
                char q[8] = { 0 };
                mv(q, s + i, MIN(b - i, 4));
                int n = MAX(utf8_get(q, &cp), 1);
                x += MAX(text_wn(e->font, e->size, s + i, MIN(n, b - i)), 0.1f);
                i += n;
            }
        }
        return x;
    }
    while (a < b) {
        const char *t = memchr(s + a, '\t', b - a);
        int k = t ? t - (s + a) : b - a;
        if (k) x += text_wn(e->font, e->size, s + a, k);
        a += k;
        if (t) {
            float w = cw * e->tab;
            x = (floorf(x / w + 0.01f) + 1) * w;
            a++;
        }
    }
    return x;
}

static int row_end(struct edit *e, int l, int a) {
    struct eline *q = &e->ln[l];
    if (!e->wrap || q->n - a <= 4) return q->n;
    if (e->font == F_MONO && (q->n - a) * cell(e) <= e->wrap_w && !memchr(q->s + a, '\t', q->n - a)) return q->n;
    float x = 0;
    int brk = -1;
    for (int i = a; i < q->n;) {
        u32 cp;
        char b[8] = { 0 };
        mv(b, q->s + i, MIN(q->n - i, 4));
        int n = MIN(MAX(utf8_get(b, &cp), 1), q->n - i);
        x = adv(e, q->s, i, i + n, x);
        if (x > e->wrap_w && i > a && b[0] != ' ') return brk > a ? brk : i;
        i += n;
        if (b[0] == ' ' || b[0] == '\t' || b[0] == '-') brk = i;
    }
    return q->n;
}

static int rows(struct edit *e, int l) {
    struct eline *q = &e->ln[l];
    if (!e->wrap) return 1;
    if (!q->rows) {
        int n = 0, a = 0;
        do {
            a = row_end(e, l, a);
            n++;
        } while (a < q->n && n < 60000);
        q->rows = n;
    }
    return q->rows;
}

static int first_row(struct edit *e, int l) {
    if (!e->wrap) return l;
    int n = 0;
    for (int i = 0; i < l; i++) n += rows(e, i);
    return n;
}

// line and first byte of a row
static int row_line(struct edit *e, int row, int *a) {
    *a = 0;
    if (!e->wrap) return CLAMP(row, 0, e->nl - 1);
    for (int l = 0; l < e->nl; l++) {
        int n = rows(e, l);
        if (row < n) {
            for (; row > 0; row--) *a = row_end(e, l, *a);
            return l;
        }
        row -= n;
    }
    int l = e->nl - 1;
    for (int k = rows(e, l) - 1; k > 0; k--) *a = row_end(e, l, *a);
    return l;
}

static void where(struct edit *e, struct pos p, int *row, float *x) {
    *row = first_row(e, p.l);
    int a = 0;
    if (e->wrap)
        for (;;) {
            int b = row_end(e, p.l, a);
            if (p.c < b || b >= e->ln[p.l].n) break;
            a = b;
            ++*row;
        }
    *x = adv(e, e->ln[p.l].s, a, p.c, 0);
}

static struct pos at_x(struct edit *e, int row, float x) {
    int a, l = row_line(e, row, &a), b = row_end(e, l, a);
    struct eline *q = &e->ln[l];
    float z = 0;
    int i = a;
    while (i < b) {
        u32 cp;
        char t[8] = { 0 };
        mv(t, q->s + i, MIN(b - i, 4));
        int n = MIN(MAX(utf8_get(t, &cp), 1), b - i);
        float y = adv(e, q->s, i, i + n, z);
        if ((z + y) / 2 > x) break;
        z = y;
        i += n;
    }
    if (i == b && b < q->n && i > a) i = utf8_prev(q->s, i);
    return (struct pos){ l, i };
}

static void vertical(struct edit *e, struct caret *c, int d, int total) {
    int r;
    float x;
    where(e, c->p, &r, &x);
    if (c->want < 0) c->want = x;
    int n = r + d;
    if (n < 0) c->p = (struct pos){ 0, 0 };
    else if (n >= total) c->p = (struct pos){ e->nl - 1, e->ln[e->nl - 1].n };
    else c->p = at_x(e, n, c->want);
}

// ---- completion: words of this text and of the language -----------------------------------------
static void suggest(struct edit *e) {
    struct pos p = e->c[0].p;
    struct eline *q = &e->ln[p.l];
    int a = p.c;
    while (a > 0 && cls(q->s[a - 1]) == 1) a--;
    int n = p.c - a, of = a - 1;
    e->ac.on = false;
    bool dot = e->words && a > 1 && q->s[a - 1] == '.', nocase = e->lang->flags & LF_NOCASE, caps = nocase;
    if (n < (dot ? 0 : 2) || n > 40 || e->nc > 1 || (n && isdigit((u8)q->s[a])) || (p.c < q->n && cls(q->s[p.c]) == 1))
        return;
    while (dot && of > 0 && cls(q->s[of - 1]) == 1) of--;
    const char *w = q->s + a;
    e->ac.n = 0;
    e->ac.plen = n;
    static u8 kd[8192];
    if (e->hl_ok > p.l && q->n < (int)sizeof(kd)) {
        hl_line(e->lang, q->s, q->n, q->st, kd);
        if (n && (kd[a] == HK_COMMENT || kd[a] == HK_STRING)) return;
    }
    for (int i = 0; i < n; i++) caps &= !islower((u8)w[i]);
#define TRY(s, k)                                                                         \
    if ((k) > n && (k) < 63 && !strncasecmp(s, w, n) && e->ac.n < 8) {                    \
        bool dup = false;                                                                 \
        for (int j = 0; j < e->ac.n; j++)                                                 \
            dup |= !(nocase ? strncasecmp : strncmp)(e->ac.w[j], s, k) && !e->ac.w[j][k]; \
        if (!dup) {                                                                       \
            mv(e->ac.w[e->ac.n], s, k);                                                   \
            e->ac.w[e->ac.n++][k] = 0;                                                    \
        }                                                                                 \
    }
    if (e->words)
        for (const char *s = e->words(e, dot ? q->s + of : NULL, dot ? a - 1 - of : 0); s && *s;) {
            int k = strcspn(s, " ");
            TRY(s, k) s += k;
            while (*s == ' ') s++;
        }
    for (int d = 0; d < 4000 && e->ac.n < 8 && !dot; d++)
        for (int s = 0; s < (d ? 2 : 1); s++) {
            int l = s ? p.l + d : p.l - d;
            if (l < 0 || l >= e->nl) continue;
            struct eline *r = &e->ln[l];
            if (r->n > 4000) continue;
            for (int i = 0; i < r->n;) {
                if (cls(r->s[i]) != 1) {
                    i++;
                    continue;
                }
                int b = i;
                while (b < r->n && cls(r->s[b]) == 1) b++;
                if (!(l == p.l && i == a)) TRY(r->s + i, b - i) i = b;
            }
        }
    const char *L[3] = { e->lang->kw, e->lang->ty, e->lang->co };
    for (int i = 0; i < 3 && !dot; i++)
        for (const char *s = L[i]; s && *s;) {
            int k = strcspn(s, " "), had = e->ac.n;
            TRY(s, k) s += k;
            for (char *c = e->ac.w[had]; caps && had < e->ac.n && *c; c++) *c = toupper((u8)*c);
            while (*s == ' ') s++;
        }
    e->ac.on = e->ac.n > 0;
    e->ac.sel = 0;
    e->ac.at = p;
    e->ac.rev = e->rev;
}

static bool offered(struct edit *e) {
    return e->ac.on && e->nc == 1 && e->ac.rev == e->rev && !cmp(e->ac.at, e->c[0].p) && !has_sel(&e->c[0]);
}

static void take_word(struct edit *e) {
    struct pos p = e->c[0].p, a = { p.l, p.c - e->ac.plen };
    const char *w = e->ac.w[e->ac.sel];
    e->grp++;
    e->kind = 0;
    struct pos z = change(e, a, p, w, strlen(w));
    one(e, z, z);
    e->ac.on = false;
    e->reveal = true;
}

// ---- typing -------------------------------------------------------------------------------------
static bool closer(char c) { return c == ')' || c == ']' || c == '}' || c == '"' || c == '\'' || c == '`'; }

static char partner(char c) {
    return c == '(' ? ')' : c == '[' ? ']' : c == '{' ? '}' : c == '"' || c == '\'' || c == '`' ? c : 0;
}

static void type_char(struct edit *e, u32 ch) {
    char s[8];
    int n = utf8_put(s, ch);
    group(e, ch == ' ' ? 0 : 1);
    if (!e->code || ch >= 128) {
        ed_insert(e, s, n);
        return;
    }
    char c = ch, m = partner(c);
    bool quote = m == c;
    bool sel = has_sel(&e->c[0]);
    for (int i = e->nc - 1; i >= 0; i--) {
        struct caret *k = &e->c[i];
        struct eline *q = &e->ln[k->p.l];
        char nx = k->p.c < q->n ? q->s[k->p.c] : 0, pv = k->p.c ? q->s[k->p.c - 1] : 0;
        struct pos z;
        if (sel && m && has_sel(k)) {
            struct pos a = lo(k), b = hi(k);
            change(e, b, b, &m, 1);
            struct pos x = change(e, a, a, s, 1);
            if (b.l == a.l) b.c++;
            *k = (struct caret){ b, x, -1 };
            continue;
        }
        if (!has_sel(k) && closer(c) && nx == c) {
            k->p.c++;
            k->a = k->p;
            k->want = -1;
            continue;
        }
        bool pair = m && !has_sel(k) && (!nx || strchr(" \t)]},;:", nx)) &&
            !(quote && (cls(pv) == 1 || pv == c || pv == '\\')) &&
            !(c == '\'' && e->lang->flags & (LF_LIFE | LF_NOSQ | LF_LISP));
        if (pair) {
            char t[2] = { c, m };
            z = change(e, k->p, k->p, t, 2);
            z.c--;
        } else z = change(e, lo(k), hi(k), s, 1);
        *k = (struct caret){ z, z, -1 };
        // a closing bracket moves back to the level of its partner
        if (strchr("}])", c) && !pair) {
            q = &e->ln[z.l];
            int ind = indent_of(q);
            if (ind == z.c - 1 && ind) {
                int depth = 1;
                for (int l = z.l - 1; l >= 0 && l > z.l - 3000; l--) {
                    struct eline *o = &e->ln[l];
                    for (int x = o->n - 1; x >= 0; x--) {
                        if (o->s[x] == c) depth++;
                        else if (partner(o->s[x]) == c && !--depth) {
                            int w = indent_of(o);
                            char *t = malloc(w + 1);
                            mv(t, o->s, w);
                            change(e, (struct pos){ z.l, 0 }, (struct pos){ z.l, ind }, t, w);
                            free(t);
                            k->p = k->a = (struct pos){ z.l, w + 1 };
                            l = -1;
                            break;
                        }
                    }
                }
            }
        }
    }
    tidy(e);
    e->reveal = true;
}

static void newline(struct edit *e) {
    e->grp++;
    e->kind = 0;
    for (int i = e->nc - 1; i >= 0; i--) {
        struct caret *k = &e->c[i];
        struct pos a = lo(k), b = hi(k);
        struct eline *q = &e->ln[a.l];
        int ind = MIN(indent_of(q), a.c), z = a.c;
        while (z > 0 && (q->s[z - 1] == ' ' || q->s[z - 1] == '\t')) z--;
        char pv = z ? q->s[z - 1] : 0, nx = b.c < e->ln[b.l].n ? e->ln[b.l].s[b.c] : 0;
        bool open = e->code && (strchr("{[(", pv ? pv : 1) || (pv == ':' && e->lang->flags & LF_COLON)),
             split = open && nx && partner(pv) == nx;
        char *t = malloc(2 * ind + 40);
        int n = 0, back;
        t[n++] = '\n';
        if (ind) mv(t + n, q->s, ind);
        n += ind;
        // the next point of a list
        if (e->lang->flags & LF_MD || !e->code) {
            int s = ind;
            if (s + 1 < a.c && strchr("-*+", q->s[s]) && q->s[s + 1] == ' ') {
                if (s + 2 == a.c && !has_sel(k)) {
                    struct pos y = change(e, (struct pos){ a.l, s }, a, "", 0);
                    *k = (struct caret){ y, y, -1 };
                    free(t);
                    continue;
                }
                t[n++] = q->s[s];
                t[n++] = ' ';
            }
        }
        if (open) {
            if (e->spaces) {
                memset(t + n, ' ', MIN(e->tab, 16));
                n += MIN(e->tab, 16);
            } else t[n++] = '\t';
        }
        back = n;
        if (split) {
            t[n++] = '\n';
            if (ind) mv(t + n, q->s, ind);
            n += ind;
        }
        change(e, a, b, t, n);
        struct pos y = end_of(a, t, back);
        *k = (struct caret){ y, y, -1 };
        free(t);
    }
    tidy(e);
    e->reveal = true;
}

static void erase(struct edit *e, int d, bool by_word) {
    group(e, has_sel(&e->c[0]) || by_word ? 0 : d < 0 ? 2 : 3);
    for (int i = e->nc - 1; i >= 0; i--) {
        struct caret *k = &e->c[i];
        struct pos a = lo(k), b = hi(k);
        if (!has_sel(k)) {
            struct eline *q = &e->ln[a.l];
            if (d > 0) b = by_word ? word(e, a, 1) : step(e, a, 1);
            else if (by_word) a = word(e, a, -1);
            else {
                char pv = a.c ? q->s[a.c - 1] : 0, nx = a.c < q->n ? q->s[a.c] : 0;
                if (e->code && pv && nx && partner(pv) == nx) {
                    a.c--;
                    b.c++;
                } else if (e->code && e->spaces && a.c && a.c <= indent_of(q) && pv == ' ') {
                    int w = (a.c - 1) % e->tab + 1;
                    while (w && a.c && q->s[a.c - 1] == ' ') {
                        a.c--;
                        w--;
                    }
                } else a = step(e, a, -1);
            }
        }
        struct pos z = cmp(a, b) ? change(e, a, b, "", 0) : a;
        *k = (struct caret){ z, z, -1 };
    }
    tidy(e);
    e->reveal = true;
}

// ---- the widget ---------------------------------------------------------------------------------
color hk_color(const struct scheme *s, int k) {
    static const u8 M[HK_N] = { 0, 5, 6, 3, 2, 3, 8, 4, 13, 1, 6, 1, 4, 3, 0, 14 };
    if (!s) {
        static const color D[HK_N] = { 0, RGB(0xC792EA), RGB(0x5CCFE6), RGB(0xFFB86C), RGB(0xA6E08A), RGB(0xFF9E6B),
            RGB(0x6F7A96), RGB(0x7AB4FF), RGB(0xF48FB1), RGB(0xFF7A93), RGB(0x82D9C7), RGB(0xF6C177), RGB(0x9D86FF),
            RGB(0xFFC777), RGB(0x9AA5C4), RGB(0x89DDFF) },
                           L[HK_N] = { 0, RGB(0x8A2BC2), RGB(0x0B7A8C), RGB(0xB45309), RGB(0x2C7A2C), RGB(0xB3500B),
                               RGB(0x7C869C), RGB(0x1D5FD0), RGB(0xBE2A72), RGB(0xC22F4A), RGB(0x0F766E), RGB(0x9A6700),
                               RGB(0x5B3FD6), RGB(0xA05A00), RGB(0x59647C), RGB(0x0369A1) };
        return k ? T.dark ? D[k] : L[k] : T.text;
    }
    return k == HK_TEXT || k == HK_PUNCT ? RGB(s->fg) : RGB(s->c[M[k]]);
}

static struct pos match_bracket(struct edit *e, struct pos p, struct pos *from) {
    struct pos none = { -1, 0 };
    struct eline *q = &e->ln[p.l];
    int c = p.c < q->n && strchr("()[]{}", q->s[p.c]) ? p.c : p.c > 0 && strchr("()[]{}", q->s[p.c - 1]) ? p.c - 1 : -1;
    if (c < 0) return none;
    char a = q->s[c], b = partner(a);
    int d = b ? 1 : -1;
    if (!b) b = a == ')' ? '(' : a == ']' ? '[' : '{';
    *from = (struct pos){ p.l, c };
    int depth = 0;
    static u8 kd[4096];
    for (int l = p.l, n = 0; l >= 0 && l < e->nl && n < 1500; l += d, n++) {
        struct eline *o = &e->ln[l];
        bool known = l < e->hl_ok && o->n < (int)sizeof(kd);
        if (known) hl_line(e->lang, o->s, o->n, o->st, kd);
        for (int i = l == p.l ? c : d > 0 ? 0 : o->n - 1; i >= 0 && i < o->n; i += d) {
            if (known && (kd[i] == HK_STRING || kd[i] == HK_COMMENT)) continue;
            if (o->s[i] == a) depth++;
            else if (o->s[i] == b && !--depth) return (struct pos){ l, i };
        }
    }
    return none;
}

static bool keys(struct ui *u, struct edit *e, int page, int total) {  // true when the key was used
    int m = u->mods & 15, k = u->key;
    bool sh = m & M_SHIFT, ct = m & M_CTRL, al = m & M_ALT;
    if (m & M_SUPER) return false;
    u32 c = u->ch < 128 ? toupper(u->ch) : 0;
    if (!ct && !al && u->ch >= 32 && u->ch != 127) {
        if (e->ro) return false;
        type_char(e, u->ch);
        if (e->complete && e->code && (cls(MIN(u->ch, 200u)) == 1 || (u->ch == '.' && e->words))) suggest(e);
        else e->ac.on = false;
        return true;
    }
    if (!offered(e)) e->ac.on = false;
    if (e->ac.on) {
        if (k == KEY_DOWN || k == KEY_UP) {
            e->ac.sel = (e->ac.sel + (k == KEY_DOWN ? 1 : e->ac.n - 1)) % e->ac.n;
            return true;
        }
        if (k == KEY_TAB || (k == KEY_ENTER && !m)) {
            take_word(e);
            return true;
        }
        if (k == KEY_ESC) {
            e->ac.on = false;
            return true;
        }
        if (k != KEY_BACKSPACE) e->ac.on = false;
    }
    if (al && !ct && (k == KEY_UP || k == KEY_DOWN)) {
        if (sh) {
            if (k == KEY_UP) {
                struct caret o = e->c[0];
                ed_do(u, e, ED_DUP);
                if (!has_sel(&o)) one(e, o.p, o.a);
            } else ed_do(u, e, ED_DUP);
        } else ed_do(u, e, k == KEY_UP ? ED_UP : ED_DOWN);
        return true;
    }
    if (ct && al && (k == KEY_UP || k == KEY_DOWN)) {
        if (e->nc < LEN(e->c)) {
            struct caret n = e->c[k == KEY_UP ? 0 : e->nc - 1];
            n.a = n.p;
            struct pos o = n.p;
            vertical(e, &n, k == KEY_UP ? -1 : 1, total);
            n.a = n.p;
            if (cmp(o, n.p)) {
                e->c[e->nc++] = n;
                tidy(e);
            }
        }
        e->reveal = true;
        return true;
    }
    int d = 0;
    struct pos to;
    if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_HOME || k == KEY_END || k == KEY_UP || k == KEY_DOWN ||
        k == KEY_PGUP || k == KEY_PGDN) {
        if (al) return false;
        e->kind = 0;
        for (int i = 0; i < e->nc; i++) {
            struct caret *q = &e->c[i];
            bool v = false;
            to = q->p;
            switch (k) {
            case KEY_LEFT: to = !sh && has_sel(q) && !ct ? lo(q) : ct ? word(e, q->p, -1) : step(e, q->p, -1); break;
            case KEY_RIGHT: to = !sh && has_sel(q) && !ct ? hi(q) : ct ? word(e, q->p, 1) : step(e, q->p, 1); break;
            case KEY_HOME:
                if (ct) to = (struct pos){ 0, 0 };
                else {
                    int r;
                    float x;
                    where(e, q->p, &r, &x);
                    int a;
                    row_line(e, r, &a);
                    int ind = indent_of(&e->ln[q->p.l]);
                    to.c = a ? a : q->p.c == ind ? 0 : ind;
                }
                break;
            case KEY_END:
                if (ct) to = (struct pos){ e->nl - 1, e->ln[e->nl - 1].n };
                else {
                    int r, a;
                    float x;
                    where(e, q->p, &r, &x);
                    row_line(e, r, &a);
                    int b = row_end(e, q->p.l, a);
                    to.c = b < e->ln[q->p.l].n ? utf8_prev(e->ln[q->p.l].s, b) : b;
                }
                break;
            case KEY_UP:
            case KEY_DOWN:
                if (ct) {
                    e->sc.to = clampf(e->sc.to + (k == KEY_UP ? -40 : 40), 0, 1e9);
                    return true;
                }
                d = k == KEY_UP ? -1 : 1;
                v = true;
                break;
            case KEY_PGUP:
                d = -page;
                v = true;
                break;
            case KEY_PGDN:
                d = page;
                v = true;
                break;
            }
            if (v) {
                vertical(e, q, d, total);
                if (!sh) q->a = q->p;
            } else {
                q->p = to;
                if (!sh) q->a = to;
                q->want = -1;
            }
        }
        tidy(e);
        e->reveal = true;
        return true;
    }
    if (k == KEY_ESC) {
        if (e->nc > 1) {
            e->nc = 1;
            return true;
        }
        if (has_sel(&e->c[0])) {
            e->c[0].a = e->c[0].p;
            return true;
        }
        return false;
    }
    if (ct && !al) switch (c) {
        case 'Z': ed_undo(e, sh); return true;
        case 'Y': ed_undo(e, true); return true;
        case 'A': ed_do(u, e, ED_ALL); return true;
        case 'C':
            if (sh) return false;
            ed_do(u, e, ED_COPY);
            return true;
        case 'X': ed_do(u, e, ED_CUT); return true;
        case 'V': ed_do(u, e, ED_PASTE); return true;
        case 'D':
            if (!e->code) return false;
            ed_do(u, e, sh ? ED_DUP : ED_NEXT);
            return true;
        case 'K':
            if (!sh) return false;
            ed_do(u, e, ED_DELLINE);
            return true;
        case '/': ed_do(u, e, ED_COMMENT); return true;
        case ']': ed_do(u, e, ED_INDENT); return true;
        case '[': ed_do(u, e, ED_OUTDENT); return true;
        case 'L': {
            for (int i = 0; i < e->nc; i++) {
                struct caret *q = &e->c[i];
                struct pos a = lo(q), b = hi(q);
                q->a = (struct pos){ a.l, 0 };
                q->p = b.l + 1 < e->nl ? (struct pos){ b.l + 1, 0 } : (struct pos){ b.l, e->ln[b.l].n };
            }
            tidy(e);
            return true;
        }
        }
    if (e->ro) return false;
    if (k == KEY_BACKSPACE) {
        bool ac = e->ac.on;
        erase(e, -1, ct);
        if (ac) suggest(e);
        return true;
    }
    if (k == KEY_DELETE) {
        if (sh) ed_do(u, e, ED_CUT);
        else erase(e, 1, ct);
        return true;
    }
    if ((k == KEY_ENTER || k == KEY_KPENTER) && !al) {
        if (ct)
            for (int i = 0; i < e->nc; i++) e->c[i].p = e->c[i].a = (struct pos){ e->c[i].p.l, e->ln[e->c[i].p.l].n };
        newline(e);
        return true;
    }
    if (k == KEY_INSERT && sh) {
        ed_do(u, e, ED_PASTE);
        return true;
    }
    if (k == KEY_TAB && !ct && !al) {
        bool multi = false;
        for (int i = 0; i < e->nc; i++) multi |= e->c[i].p.l != e->c[i].a.l;
        if (sh) {
            indent(e, true);
            return true;
        }
        if (multi) {
            indent(e, false);
            return true;
        }
        e->grp++;
        e->kind = 0;
        if (!e->spaces) {
            ed_insert(e, "\t", 1);
            return true;
        }
        for (int i = e->nc - 1; i >= 0; i--) {
            struct caret *q = &e->c[i];
            struct pos a = lo(q);
            int col = (int)(adv(e, e->ln[a.l].s, 0, a.c, 0) / cell(e) + 0.5f), n = e->tab - col % e->tab;
            struct pos z = change(e, a, hi(q), "                ", MIN(n, 16));
            *q = (struct caret){ z, z, -1 };
        }
        tidy(e);
        e->reveal = true;
        return true;
    }
    return false;
}

// ---- the small map beside the text ---------------------------------------------------------------
#define MAP_H 3.0f  // one line of the file

struct mapq {
    const struct edit *e;
    float x, y, w;
    int first, n;
};

static void map_paint(struct canvas *c, const void *arg) {
    const struct mapq *q = arg;
    u8 k[400];
    for (int i = 0; i < q->n; i++) {
        const struct eline *L = &q->e->ln[q->first + i];
        float y = q->y + i * MAP_H;
        struct box b = to_px(c, R(q->x, y, q->w, MAP_H));
        if (b.y1 <= c->clip.y0 || b.y0 >= c->clip.y1) continue;
        int n = MIN(L->n, (int)sizeof(k)), col = 0;
        hl_line(q->e->lang, L->s, n, L->st, k);
        for (int a = 0; a < n && col < q->w;) {
            if (L->s[a] == '\t' || L->s[a] == ' ') {
                col = L->s[a] == ' ' ? col + 1 : (col / q->e->tab + 1) * q->e->tab;
                a++;
                continue;
            }
            int z = a, from = col;
            while (z < n && L->s[z] != ' ' && L->s[z] != '\t' && k[z] == k[a] && col < q->w)
                col += (L->s[z++] & 0xC0) != 0x80;
            fill(c, R(q->x + from, y, col - from, 2), alpha(hk_color(q->e->sch, k[a]), 0.62f));
            a = z;
        }
    }
}

// first line of the map, and where the visible part of the text lies in it
static int map_at(struct edit *e, struct rect r, float lh, int total, float text_h, float *y, float *h) {
    int cap = r.h / MAP_H, first = 0;
    float max = MAX(text_h - r.h, 1), f = clampf(e->sc.y / max, 0, 1), rows = MIN(r.h / lh, total);
    float k = (float)e->nl / MAX(total, 1);  // wrapped lines need several rows, but one line of the map
    if (e->nl > cap) first = f * (e->nl - cap) + 0.5f;
    *h = MAX(rows * k * MAP_H, 10);
    *y = r.y + (e->sc.y / lh * k - first) * MAP_H;
    return first;
}

static void map_use(struct ui *u, u64 id, struct rect r, struct edit *e, float lh, int total, float text_h) {
    static float grab;
    int h = ui_hit(u, id + 900, r);
    float y, ph, max = MAX(text_h - r.h, 0);
    map_at(e, r, lh, total, text_h, &y, &ph);
    if (h & H_PRESS) grab = u->my >= y && u->my < y + ph ? u->my - y : ph / 2;
    if (h & H_DOWN) {
        float way = MIN(r.h, e->nl * MAP_H) - ph;
        bool all = e->nl * MAP_H <= r.h;
        float to = all ? (u->my - grab - r.y) / MAP_H * total / e->nl * lh
            : way > 0  ? (u->my - grab - r.y) / way * max
                       : 0;
        e->sc.to = clampf(to, 0, max);
        if (!(h & H_PRESS)) e->sc.y = e->sc.to;
        ui_wake(u, 0.02);
    }
}

static void map_draw(struct ui *u, struct rect r, struct edit *e, float lh, int total, float text_h, color fg) {
    float y, ph;
    int first = map_at(e, r, lh, total, text_h, &y, &ph), n = MIN((int)(r.h / MAP_H) + 1, e->nl - first);
    static u8 k[65536];
    while (e->hl_ok < first + n) {
        struct eline *q = &e->ln[e->hl_ok - 1];
        e->ln[e->hl_ok].st = q->n > (int)sizeof(k) ? 0 : hl_line(e->lang, q->s, q->n, q->st, k);
        e->hl_ok++;
    }
    fill(u->c, R(r.x, r.y, 1 / u->c->s, r.h), alpha(fg, 0.08f));
    struct mapq q = { e, r.x + 6, r.y, r.w - 8, first, n };
    struct box old = clip_to(u->c, r);
    draw_call(u->c, r, map_paint, &q, sizeof(q),
        (u64)e->rev * 0x9E3779B97F4A7C15ull ^ (u64)(uintptr_t)e->sch ^ (u64)(uintptr_t)e->lang * 31 ^
            (u64)T.text << 20 ^ (u64)e->tab << 7);
    bool on = inside(r, u->mx, u->my);
    fill(u->c, R(r.x + 1, y, r.w - 1, ph), alpha(fg, on ? 0.13f : 0.08f));
    for (int i = 0; i < e->nc; i++) {
        int l = e->c[i].p.l - first;
        if (l >= 0 && l < n) fill(u->c, R(r.x + 1, r.y + l * MAP_H, 3, 2), T.accent);
    }
    for (int i = 0; i < e->ndg; i++) {
        int l = e->dg[i].l - first;
        if (l >= 0 && l < n)
            fill(u->c, R(r.x + 1, r.y + l * MAP_H - 0.5f, r.w - 1, 3), alpha(e->dg[i].warn ? T.warn : T.bad, 0.75f));
    }
    u->c->clip = old;
}

bool ed_view(struct ui *u, struct rect r, struct edit *e) {
    u64 id = ptr_id(u, e);
    int rev = e->rev;
    const struct scheme *s = e->sch;
    color bg = s ? RGB(s->bg) : T.bg, fg = s ? RGB(s->fg) : T.text;
    if (!e->size) e->size = P.font_size;
    float cw = cell(e), lh = roundf(e->size * (e->code ? 1.58f : 1.65f) * u->c->s) / u->c->s;
    if (!e->plain) fill(u->c, r, bg);
    int dig = 2;
    for (int n = e->nl; n > 99; n /= 10) dig++;
    float gut = e->nums ? dig * cw + 30 : 14;
    float map = r.w > 560 ? e->map : 0;
    float ww = r.w - gut - 22 - map;
    if (e->wrap && fabsf(ww - e->wrap_w) > 0.5f) {
        e->wrap_w = MAX(ww, 60);
        for (int i = 0; i < e->nl; i++) e->ln[i].rows = 0;
    }
    int total = first_row(e, e->nl);
    bool foc = text_focus(u, id);
    float text_h = total * lh + (e->ro && e->plain ? 0 : e->code ? r.h * 0.4f : 40);
    struct rect area = R(r.x + gut, r.y, r.w - gut - 12 - map, r.h);
    if (map) map_use(u, id, R(r.x + r.w - 12 - map, r.y, map, r.h), e, lh, total, text_h);
    if (foc && u->key && !u->key_used && !u->pop.id && u->state & 1) {
        if (keys(u, e, MAX((int)(r.h / lh) - 1, 1), total)) {
            u->key_used = true;
            e->blink = u->t;
            total = first_row(e, e->nl);
        }
    }
    if (u->wheel && inside(r, u->mx, u->my) && u->mods & M_SHIFT) {
        u->wheel_x += u->wheel;
        u->wheel = 0;
    }
    if (u->wheel_x && !e->wrap && inside(r, u->mx, u->my)) {
        e->sx = MAX(e->sx + u->wheel_x * 48, 0);
        u->wheel_x = 0;
    }
    if (e->reveal) {
        e->reveal = false;
        int row;
        float x;
        where(e, e->c[e->nc - 1].p, &row, &x);
        float y = row * lh, m = MIN(lh * 2, r.h / 4);
        if (y - m < e->sc.to) e->sc.to = MAX(y - m, 0);
        if (y + lh + m > e->sc.to + r.h) e->sc.to = y + lh + m - r.h;
        if (fabsf(e->sc.to - e->sc.y) > r.h * 3) e->sc.y = e->sc.to;
        if (!e->wrap) {
            if (x < e->sx + 10) e->sx = MAX(x - 60, 0);
            if (x > e->sx + area.w - 30) e->sx = x - area.w + 80;
        }
    }
    struct rect c = scroll_begin(u, r, &e->sc);
    float top = c.y, x0 = area.x + 4 - e->sx;
    int h = ui_hit(u, id, R(r.x, r.y, r.w - 12 - map, r.h)), mr = CLAMP((int)floorf((u->my - top) / lh), 0, total - 1);
    bool in_gut = u->mx < area.x;
    if (h & H_HOVER) u->cursor = in_gut ? CUR_ARROW : CUR_TEXT;
    struct pos mp = { 0, 0 };
    if (h & (H_HOVER | H_DOWN)) mp = at_x(e, mr, u->mx - x0);
    if (u->my > top + total * lh) mp = (struct pos){ e->nl - 1, e->ln[e->nl - 1].n };
    if (h & H_PRESS || (h & H_RCLICK && !has_sel(&e->c[0]))) {
        u->focus = id;
        e->ac.on = false;
        e->kind = 0;
        e->blink = u->t;
        static double lt;
        static struct pos lp;
        if (in_gut) {
            one(e, mp.l + 1 < e->nl ? (struct pos){ mp.l + 1, 0 } : (struct pos){ mp.l, e->ln[mp.l].n },
                (struct pos){ mp.l, 0 });
            e->drag = 3;
        } else if (u->dbl) {
            struct pos a, b;
            word_at(e, mp, &a, &b);
            one(e, b, a);
            e->drag = 2;
            lt = u->t;
            lp = mp;
        } else if (u->t - lt < P.dbl_ms / 1000.0 * 1.4 && lp.l == mp.l) {
            one(e, mp.l + 1 < e->nl ? (struct pos){ mp.l + 1, 0 } : (struct pos){ mp.l, e->ln[mp.l].n },
                (struct pos){ mp.l, 0 });
            e->drag = 3;
        } else if (u->mods & M_ALT && e->nc < LEN(e->c)) {
            e->c[e->nc++] = (struct caret){ mp, mp, -1 };
            tidy(e);
            e->drag = 0;
        } else if (u->mods & M_SHIFT) {
            e->nc = 1;
            e->c[0].p = mp;
            e->c[0].want = -1;
            e->drag = 1;
        } else {
            one(e, mp, mp);
            e->drag = 1;
        }
        e->drag_a = lo(&e->c[0]);
        e->drag_b = hi(&e->c[0]);
    } else if (h & H_RCLICK) u->focus = id;
    else if (h & H_DOWN && e->drag && u->down) {
        if (u->my < r.y || u->my > r.y + r.h) {
            e->sc.to =
                clampf(e->sc.to + (u->my < r.y ? u->my - r.y : u->my - r.y - r.h) * 0.6f, 0, MAX(text_h - r.h, 0));
            ui_wake(u, 0.03);
        }
        if (e->drag == 1) e->c[0].p = mp;
        else {
            struct pos a = mp, b = mp;
            if (e->drag == 2) word_at(e, mp, &a, &b);
            else {
                a.c = 0;
                b = mp.l + 1 < e->nl ? (struct pos){ mp.l + 1, 0 } : (struct pos){ mp.l, e->ln[mp.l].n };
            }
            if (cmp(a, e->drag_a) < 0) {
                e->c[0].p = a;
                e->c[0].a = e->drag_b;
            } else {
                e->c[0].a = e->drag_a;
                e->c[0].p = cmp(b, e->drag_b) > 0 ? b : e->drag_b;
            }
        }
        e->c[0].want = -1;
    }
    if (h & H_RCLICK) menu_open(u, e);
    // what is visible
    int row0 = MAX((int)((r.y - top) / lh), 0), row1 = MIN((int)((r.y + r.h - top) / lh) + 1, total), a0,
        l0 = row_line(e, MIN(row0, total - 1), &a0);
    static u8 kd[65536];
    int lim = MIN(l0 + (row1 - row0) + 2, e->nl);
    while (e->hl_ok < lim) {
        struct eline *q = &e->ln[e->hl_ok - 1];
        e->ln[e->hl_ok].st = q->n > (int)sizeof(kd) ? 0 : hl_line(e->lang, q->s, q->n, q->st, kd);
        e->hl_ok++;
    }
    struct pos bf = { -1, 0 }, bt = { -1, 0 };
    if (foc && e->code && !has_sel(&e->c[0])) bt = match_bracket(e, e->c[0].p, &bf);
    char occ[64] = "";
    if (e->code && e->nc == 1 && has_sel(&e->c[0]) && e->c[0].p.l == e->c[0].a.l && !*e->find) {
        struct pos a = lo(&e->c[0]), b = hi(&e->c[0]);
        bool w = b.c - a.c > 1 && b.c - a.c < 63;
        for (int i = a.c; w && i < b.c; i++) w = cls(e->ln[a.l].s[i]) == 1;
        if (w) snprintf(occ, sizeof(occ), "%.*s", b.c - a.c, e->ln[a.l].s + a.c);
    }
    int no = strlen(occ);
    if (e->nums)
        for (int i = 0; i < e->nc; i++)
            if (!has_sel(&e->c[i])) {
                int rw;
                float x;
                where(e, e->c[i].p, &rw, &x);
                if (rw >= row0 && rw < row1 && foc) fill(u->c, R(r.x, top + rw * lh, r.w, lh), alpha(fg, 0.045f));
            }
    struct box all = clip_to(u->c, R(area.x, r.y, r.w - gut - (map ? map + 12 : 0), r.h));
    for (int row = row0, l = l0, a = a0; row < row1 && l < e->nl; row++) {
        struct eline *q = &e->ln[l];
        int b = row_end(e, l, a);
        float y = top + row * lh, ty = y + (lh - line_h(e->font, e->size)) / 2;
        bool known = q->n <= (int)sizeof(kd);
        if (known) hl_line(e->lang, q->s, q->n, q->st, kd);
        for (int i = 0; i < e->nc; i++)
            if (has_sel(&e->c[i])) {
                struct pos p = lo(&e->c[i]), z = hi(&e->c[i]);
                if (z.l < l || p.l > l) continue;
                int f = p.l < l ? a : MAX(p.c, a), t = z.l > l ? b : MIN(z.c, b);
                if (f > b || t < a || (f == t && !(z.l > l && b == q->n))) continue;
                float xa = x0 + adv(e, q->s, a, f, 0),
                      xb = x0 + adv(e, q->s, a, t, 0) + (z.l > l && b == q->n ? cw * 0.7f : 0);
                round_fill(u->c, R(xa, y, xb - xa, lh), 2, alpha(T.accent, foc ? 0.36f : 0.2f));
            }
        if (*e->find || no)
            for (int i = a, len = 0; i < b;) {
                int k = -1;
                if (*e->find) k = match_in(e, l, i, &len);
                else {
                    for (int j = i; j + no <= b; j++)
                        if (!memcmp(q->s + j, occ, no) && (!j || cls(q->s[j - 1]) != 1) &&
                            (j + no >= q->n || cls(q->s[j + no]) != 1)) {
                            k = j;
                            len = no;
                            break;
                        }
                }
                if (k < 0 || k >= b) break;
                float xa = x0 + adv(e, q->s, a, k, 0), xb = x0 + adv(e, q->s, a, MIN(k + len, b), 0);
                round_fill(u->c, R(xa, y + 1, xb - xa, lh - 2), 3, alpha(T.warn, *e->find ? 0.28f : 0.14f));
                if (*e->find) round_line(u->c, R(xa, y + 1, xb - xa, lh - 2), 3, 1, alpha(T.warn, 0.6f));
                i = k + len;
            }
        for (int i = 0; i < 2; i++) {
            struct pos p = i ? bt : bf;
            if (bt.l >= 0 && p.l == l && p.c >= a && p.c < b) {
                float xa = x0 + adv(e, q->s, a, p.c, 0);
                round_line(u->c, R(xa - 0.5f, y + 1.5f, cw + 1, lh - 3), 3, 1, alpha(fg, 0.45f));
            }
        }
        if (e->code && !a) {
            int ind = indent_of(q);
            float xi = adv(e, q->s, 0, ind, 0), st = cw * e->tab;
            for (float g = st; g < xi - 1; g += st) fill(u->c, R(x0 + g, y, 1 / u->c->s, lh), alpha(fg, 0.10f));
        }
        for (int i = 0; i < e->ndg; i++)
            if (e->dg[i].l == l && !a) {
                float xa = x0 + adv(e, q->s, 0, indent_of(q), 0), xb = x0 + adv(e, q->s, 0, q->n, 0);
                fill(u->c, R(xa, y + lh - 2, MAX(xb - xa, 8), 1.5f), e->dg[i].warn ? T.warn : T.bad);
                text_in(u->c, R(xb + 24, y, 900, lh), A_LEFT, F_REG, e->size - 1, e->dg[i].msg,
                    alpha(e->dg[i].warn ? T.warn : T.bad, 0.9f));
            }
        float x = 0;
        for (int i = a; i < b;) {
            int k = known ? kd[i] : 0, j = i + 1;
            if (q->s[i] == '\t') {
                x = adv(e, q->s, i, i + 1, x);
                i++;
                continue;
            }
            while (j < b && q->s[j] != '\t' &&
                ((known ? kd[j] : 0) == k || q->s[j] == ' ' || ((u8)q->s[j] & 0xC0) == 0x80) && j - i < 400)
                j++;
            float nx = adv(e, q->s, i, j, x);
            if (x0 + nx > area.x && x0 + x < area.x + area.w + 20) {
                int f = e->font;
                if (k == HK_HEAD) f = f == F_MONO ? F_MONOBOLD : F_BOLD;
                text_n(u->c, f, e->size, x0 + x, ty, q->s + i, j - i, hk_color(s, k));
            }
            x = nx;
            i = j;
            if (x0 + x > area.x + area.w + 20 && e->font == F_MONO) break;
        }
        if (b >= q->n) {
            l++;
            a = 0;
        } else a = b;
    }
    bool on = foc && u->state & 1 && (fmod(u->t - e->blink, 1.06) < 0.55 || headless);
    if (foc && u->state & 1) ui_wake(u, 0.27);
    struct rect cr = { 0 };
    for (int i = 0; i < e->nc; i++) {
        int rw;
        float x;
        where(e, e->c[i].p, &rw, &x);
        struct rect k = R(x0 + x - 0.75f, top + rw * lh + 1, 1.75f, lh - 2);
        if (!i) cr = k;
        if (on && rw >= row0 && rw < row1) fill(u->c, k, s ? RGB(s->cur) : T.accent);
    }
    u->c->clip = all;
    if (e->nums) {
        int cur = e->c[0].p.l;
        if (e->sx > 0) fill(u->c, R(area.x - 1, r.y, 1, r.h), alpha(fg, 0.10f));
        for (int row = row0, l = l0, a = a0; row < row1 && l < e->nl; row++) {
            float y = top + row * lh;
            int b = row_end(e, l, a);
            if (!a) {
                struct diag *d = NULL;
                for (int i = 0; i < e->ndg; i++)
                    if (e->dg[i].l == l && (!d || d->warn)) d = &e->dg[i];
                if (d) disc(u->c, r.x + 9, y + lh / 2, 3.5f, d->warn ? T.warn : T.bad);
                text_in(u->c, R(r.x + 14, y, gut - 26, lh), A_RIGHT, F_MONO, e->size - 1, sfmt("%d", l + 1),
                    l == cur ? alpha(fg, 0.9f) : alpha(fg, 0.34f));
            }
            if (b >= e->ln[l].n) {
                l++;
                a = 0;
            } else a = b;
        }
    }
    if (map) map_draw(u, R(r.x + r.w - 12 - map, r.y, map, r.h), e, lh, total, text_h, fg);
    scroll_end(u, r, &e->sc, text_h);
    if (offered(e) && foc) {
        float w = 0;
        for (int i = 0; i < e->ac.n; i++) w = MAX(w, text_w(F_MONO, e->size, e->ac.w[i]));
        w += 34;
        float ph = e->ac.n * (lh + 2) + 8;
        struct rect p = R(MIN(cr.x - e->ac.plen * cw - 10, r.x + r.w - w - 16), cr.y + lh + 3, w, ph);
        if (p.y + ph > r.y + r.h) p.y = cr.y - ph - 3;
        shadow(u->c, p, 7, 14, 4, 0x70000000);
        round_fill(u->c, p, 7, T.dark ? mix(bg, RGB(0xFFFFFF), 0.09f) : RGB(0xFFFFFF));
        round_line(u->c, p, 7, 1, alpha(fg, 0.16f));
        for (int i = 0; i < e->ac.n; i++) {
            struct rect k = R(p.x + 4, p.y + 4 + i * (lh + 2), p.w - 8, lh + 2);
            int hh = ui_hit(u, id + 700 + i, k);
            if (i == e->ac.sel || hh & H_HOVER)
                round_fill(u->c, k, 5, i == e->ac.sel ? alpha(T.accent, 0.35f) : alpha(fg, 0.07f));
            if (hh & H_PRESS) {
                e->ac.sel = i;
                take_word(e);
                u->focus = id;
                break;
            }
            text_in(u->c, R(k.x + 10, k.y, k.w - 12, k.h), A_LEFT, F_MONO, e->size, e->ac.w[i], fg);
        }
    }
    int m = menu(u, e,
        e->ro ? "copy:Copy\tCtrl+C|-|check:Select all\tCtrl+A"
            : e->code
            ? "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|-|check:Select all\tCtrl+A|-|undo:Undo\tCtrl+Z|redo:Redo\tCtrl+Y|-|code:Comment on or off\tCtrl+/|copy:Duplicate\tCtrl+Shift+D|trash:Delete the line\tCtrl+Shift+K"
            : "cut:Cut\tCtrl+X|copy:Copy\tCtrl+C|paste:Paste\tCtrl+V|-|check:Select all\tCtrl+A|-|undo:Undo\tCtrl+Z|redo:Redo\tCtrl+Y");
    if (m >= 0) {
        static const int A[] = { ED_CUT, ED_COPY, ED_PASTE, 0, ED_ALL, 0, ED_UNDO, ED_REDO, 0, ED_COMMENT, ED_DUP,
            ED_DELLINE };
        ed_do(u, e, e->ro ? m ? ED_ALL : ED_COPY : A[m]);
        u->focus = id;
        u->again = true;
    }
    if (e->rev != rev) {
        u->again = true;
        e->f_rev = -1;
    }
    return e->rev != rev;
}
