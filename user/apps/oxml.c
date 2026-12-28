// SPDX-License-Identifier: GPL-3.0-or-later
// ZIP containers and XML, the base of docx, xlsx, pptx and odt files.
#define _GNU_SOURCE
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
#include "rich.h"

// ---- XML ----------------------------------------------------------------------------------------
static bool name_end(char c) { return !c || isspace((u8)c) || c == '/' || c == '>' || c == '='; }

char *xml_decode(char *s) {  // entities, in place
    char *o = s, *r = s;
    if (!strchr(s, '&')) return s;
    while (*s) {
        if (*s != '&') {
            *o++ = *s++;
            continue;
        }
        char *e = memchr(s, ';', strnlen(s, 12));
        if (!e) {
            *o++ = *s++;
            continue;
        }
        if (s[1] == '#') {
            u32 c = s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, NULL, 16) : strtoul(s + 2, NULL, 10);
            if (!c || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
            char b[8];
            int n = utf8_put(b, c);
            n = MIN(n, (int)(e + 1 - s));
            memcpy(o, b, n);
            o += n;
            s = e + 1;
            continue;
        }
        static const struct {
            const char *n;
            char c;
        } E[] = { { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&quot;", '"' }, { "&apos;", '\'' } };
        int i = 0;
        while (i < LEN(E) && strncmp(s, E[i].n, strlen(E[i].n))) i++;
        if (i < LEN(E)) {
            *o++ = E[i].c;
            s = e + 1;
        } else *o++ = *s++;
    }
    *o = 0;
    return r;
}

// only r:id keeps its prefix, it would clash with id
static const char *plain(char *n) {
    if (!strncmp(n, "r:", 2) || !strncmp(n, "xmlns", 5)) return n;
    char *c = strchr(n, ':');
    return c ? c + 1 : n;
}

struct xml *xml_parse(const char *src, size_t n) {
    char *s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, src, n);
    s[n] = 0;
    return xml_take(s, n);
}

struct xml *xml_take(char *s, size_t n) {
    if (n > 2 && ((u8)s[0] == 0xFF || (u8)s[0] == 0xFE)) {  // UTF-16 does not occur in office files
        free(s);
        return NULL;
    }
    struct xml *x = calloc(1, sizeof(*x));
    x->m = calloc(1, sizeof(*x->m));
    x->b = s;
    for (size_t i = 0; i < n; i++)
        if (!s[i]) s[i] = ' ';
    struct xn *root = get(x->m, sizeof(*root)), *at = root, *last[256] = { 0 };
    int depth = 0, skip = 0;
    x->root = root;
#define ADD(N)                                   \
    do {                                         \
        struct xn *n_ = (N);                     \
        n_->up = at;                             \
        if (last[depth]) last[depth]->next = n_; \
        else at->kid = n_;                       \
        last[depth] = n_;                        \
    } while (0)
    // tag: s is at a '<' that the end of the text before it has replaced
    for (bool tag = false; tag || *s; tag = false) {
        if (*s != '<') {
            char *e = strchrnul(s, '<');
            bool more = *e;
            *e = 0;
            if (depth && !skip) {
                struct xn *t = get(x->m, sizeof(*t));
                t->text = xml_decode(s);
                ADD(t);
            }
            if (!more) break;
            s = e;
            tag = true;
        }
        if (!strncmp(s + 1, "!--", 3)) {
            char *e = strstr(s + 4, "-->");
            if (!e) break;
            s = e + 3;
            continue;
        }
        if (!strncmp(s + 1, "![CDATA[", 8)) {
            char *e = strstr(s + 9, "]]>");
            if (!e) break;
            *e = 0;
            if (depth && !skip) {
                struct xn *t = get(x->m, sizeof(*t));
                t->text = s + 9;
                ADD(t);
            }
            s = e + 3;
            continue;
        }
        if (s[1] == '?' || s[1] == '!') {
            char *e = strchr(s + 1, '>');
            if (!e) break;
            s = e + 1;
            continue;
        }
        if (s[1] == '/') {
            char *e = strchr(s + 1, '>');
            if (skip) skip--;
            else if (depth) {
                last[depth] = NULL;
                depth--;
                at = at->up ? at->up : root;
            }
            if (!e) break;
            s = e + 1;
            continue;
        }
        char *nm = ++s;
        while (!name_end(*s)) s++;
        if (s == nm) continue;
        char *ne = s;
        struct xn *e = get(x->m, sizeof(*e));
        const char *av[128];
        int na = 0;
        bool closed = false;
        for (;;) {
            while (isspace((u8)*s)) s++;
            if (*s == '/') {
                closed = true;
                s++;
                continue;
            }
            if (*s == '>') {
                s++;
                break;
            }
            if (!*s) break;
            closed = false;
            char *an = s;
            while (!name_end(*s)) s++;
            if (s == an) {
                s++;
                continue;
            }
            char *ae = s;
            while (isspace((u8)*s)) s++;
            if (*s != '=') continue;
            s++;
            while (isspace((u8)*s)) s++;
            char q = *s;
            if (q != '"' && q != '\'') continue;
            char *v = ++s;
            while (*s && *s != q) s++;
            if (*s) *s++ = 0;
            *ae = 0;
            if (na + 2 <= LEN(av)) {
                av[na++] = plain(an);
                av[na++] = xml_decode(v);
            }
        }
        *ne = 0;
        if (skip) {
            if (!closed) skip++;
            continue;
        }
        e->name = plain(nm);
        e->nat = na;
        if (na) {
            e->at = get(x->m, na * sizeof(*e->at));
            memcpy(e->at, av, na * sizeof(*e->at));
        }
        ADD(e);
        if (!closed) {
            if (depth >= 250) skip = 1;
            else {
                at = e;
                depth++;
                last[depth] = NULL;
            }
        }
    }
#undef ADD
    if (!root->kid) {
        xml_free(x);
        return NULL;
    }
    return x;
}

void xml_free(struct xml *x) {
    if (x) {
        arena_free(x->m);
        free(x->m);
        free(x->b);
        free(x);
    }
}

struct xn *xk(const struct xn *n, const char *path) {
    while (n && *path) {
        int l = strcspn(path, "/");
        struct xn *k = n->kid;
        while (k && !(k->name && !strncmp(k->name, path, l) && !k->name[l])) k = k->next;
        n = k;
        path += l;
        if (*path) path++;
    }
    return (struct xn *)n;
}

struct xn *xnext(const struct xn *n) {
    struct xn *k = n->next;
    while (k && !(k->name && !strcmp(k->name, n->name))) k = k->next;
    return k;
}

const char *xa(const struct xn *n, const char *name) {
    if (n)
        for (int i = 0; i < n->nat; i += 2)
            if (!strcmp(n->at[i], name)) return n->at[i + 1];
    return NULL;
}

double xnum(const struct xn *n, const char *name, double other) {
    const char *v = xa(n, name);
    if (!v) return other;
    char *e;
    double d = strtod(v, &e);
    return e == v || !isfinite(d) ? other : d;
}

void xtext(const struct xn *n, struct str *o) {
    if (!n) return;
    if (n->text) put(o, n->text, -1);
    for (struct xn *k = n->kid; k; k = k->next) xtext(k, o);
}

void xsafe(struct str *o, const char *s, int n) {
    if (n < 0) n = strlen(s);
    int a = 0;
    for (int i = 0; i <= n; i++)
        if (i == n || ((u8)s[i] < 32 && s[i] != '\t' && s[i] != '\n')) {
            if (i > a) esc(o, s + a, i - a);
            a = i + 1;
        }
}

// ---- ZIP ----------------------------------------------------------------------------------------
struct zipf {
    mz_zip_archive z;
    char name[512];
    bool made;
    struct part {
        char *name, *data;
        size_t n;
        u8 *(*make)(void *, int, size_t *);
        void *arg;
        int i;
    } *p;
    int np;
};

struct zipf *zip_made(void) {
    struct zipf *z = calloc(1, sizeof(*z));
    z->made = true;
    return z;
}

static struct part *part_new(struct zipf *z, const char *name) {
    z->p = realloc(z->p, (z->np + 1) * sizeof(*z->p));
    z->p[z->np] = (struct part){ .name = strdup(name) };
    return &z->p[z->np++];
}

void zip_part(struct zipf *z, const char *name, char *data, size_t n) {
    struct part *p = part_new(z, name);
    p->data = data ? data : strdup(""), p->n = data ? n : 0;
}

void zip_lazy(struct zipf *z, const char *name, u8 *(*make)(void *, int, size_t *), void *arg, int i) {
    struct part *p = part_new(z, name);
    p->make = make, p->arg = arg, p->i = i;
}

static char *part_get(struct zipf *z, const char *name, size_t *n, bool last) {  // last: nobody will ask again
    for (int i = 0; i < z->np; i++) {
        struct part *p = &z->p[i];
        if (strcasecmp(p->name, name)) continue;
        size_t m = p->n;
        char *b;
        if (p->make) {
            b = (char *)p->make(p->arg, p->i, &m);
            if (b && (b = realloc(b, m + 1))) b[m] = 0;
        } else if (last) {
            b = p->data ? realloc(p->data, m + 1) : NULL;
            p->data = NULL, p->n = 0;
            if (b) b[m] = 0;
        } else if ((b = p->data ? malloc(m + 1) : NULL)) {
            memcpy(b, p->data, m);
            b[m] = 0;
        }
        if (n) *n = m;
        return b;
    }
    return NULL;
}

struct zipf *zip_open(const void *data, size_t n) {
    struct zipf *z = calloc(1, sizeof(*z));
    if (!mz_zip_reader_init_mem(&z->z, data, n, 0)) {
        free(z);
        return NULL;
    }
    return z;
}

char *zip_get(struct zipf *z, const char *name, size_t *n) {
    while (*name == '/') name++;
    if (z->made) return part_get(z, name, n, false);
    int i = mz_zip_reader_locate_file(&z->z, name, NULL, 0);
    mz_zip_archive_file_stat st;
    if (i < 0 || !mz_zip_reader_file_stat(&z->z, i, &st) || st.m_uncomp_size > 256u << 20) return NULL;
    char *b = malloc(st.m_uncomp_size + 1);
    if (!b) return NULL;
    if (!mz_zip_reader_extract_to_mem(&z->z, i, b, st.m_uncomp_size, 0)) {
        free(b);
        return NULL;
    }
    b[st.m_uncomp_size] = 0;
    if (n) *n = st.m_uncomp_size;
    return b;
}

struct xml *zip_xml(struct zipf *z, const char *name) {
    size_t n;
    char *b = z->made ? part_get(z, name, &n, !strcmp(name, "word/document.xml")) : zip_get(z, name, &n);
    return b ? xml_take(b, n) : NULL;
}

const char *zip_name(struct zipf *z, int i) {
    if (z->made) return i < z->np ? z->p[i].name : NULL;
    return i < (int)mz_zip_reader_get_num_files(&z->z) && mz_zip_reader_get_filename(&z->z, i, z->name, sizeof(z->name))
        ? z->name
        : NULL;
}

void zip_close(struct zipf *z) {
    if (z) {
        if (!z->made) mz_zip_reader_end(&z->z);
        for (int i = 0; i < z->np; i++) free(z->p[i].name), free(z->p[i].data);
        free(z->p);
        free(z);
    }
}

// ---- relations between the parts ----------------------------------------------------------------
const char *rel_path(const char *dir, const char *target) {  // "../charts/chart1.xml" seen from "xl/drawings"
    static char o[4][512];
    static int k;
    char *q = o[k = (k + 1) & 3];
    if (*target == '/') {
        snprintf(q, 512, "%s", target + 1);
        return q;
    }
    char d[256];
    snprintf(d, sizeof(d), "%s", dir);
    while (!strncmp(target, "../", 3)) {
        target += 3;
        char *s = strrchr(d, '/');
        if (s) *s = 0;
        else *d = 0;
    }
    snprintf(q, 512, "%s%s%s", d, *d ? "/" : "", target);
    return q;
}

const char *rel_of(const struct xml *rels, const char *id, const char *dir) {
    for (struct xn *r = rels ? xk(rels->root, "Relationships/Relationship") : NULL; r; r = xnext(r)) {
        const char *i = xa(r, "Id"), *t = xa(r, "Target");
        if (i && t && id && !strcmp(i, id)) return rel_path(dir, t);
    }
    return NULL;
}

struct xml *rels_for(struct zipf *z, const char *part) {
    char b[600], d[512];
    snprintf(d, sizeof(d), "%s", part);
    char *s = strrchr(d, '/');
    if (!s) return NULL;
    *s = 0;
    snprintf(b, sizeof(b), "%s/_rels/%s.rels", d, s + 1);
    return zip_xml(z, b);
}

// Writing: plain headers with the sizes in front (miniz puts them behind the data, which LibreOffice refuses for stored
// files).
struct zipw {
    struct str data, dir;
    int n;
    u16 day, time;
};

static void le(struct str *o, u32 v, int n) {
    char b[4] = { v, v >> 8, v >> 16, v >> 24 };
    put(o, b, n);
}

struct zipw *zip_new(void) {
    struct zipw *w = calloc(1, sizeof(*w));
    time_t t = time(NULL);
    struct tm m;
    localtime_r(&t, &m);
    w->day = MAX(0, m.tm_year - 80) << 9 | (m.tm_mon + 1) << 5 | m.tm_mday;
    w->time = m.tm_hour << 11 | m.tm_min << 5 | m.tm_sec / 2;
    return w;
}

void zip_put(struct zipw *w, const char *name, const void *data, size_t n, bool pack) {
    size_t cn = 0;
    void *c =
        pack && n ? tdefl_compress_mem_to_heap(data, n, &cn, tdefl_create_comp_flags_from_zip_params(6, -15, 0)) : NULL;
    bool deflated = c && cn < n;
    if (!deflated) cn = n;
    u32 crc = mz_crc32(MZ_CRC32_INIT, data, n), at = w->data.n;
    int l = strlen(name);
    for (int dir = 0; dir < 2; dir++) {
        struct str *o = dir ? &w->dir : &w->data;
        le(o, dir ? 0x02014b50 : 0x04034b50, 4);
        if (dir) le(o, 20, 2);
        le(o, 20, 2);
        le(o, 0x800, 2);
        le(o, deflated ? 8 : 0, 2);
        le(o, w->time, 2);
        le(o, w->day, 2);
        le(o, crc, 4);
        le(o, cn, 4);
        le(o, n, 4);
        le(o, l, 2);
        le(o, 0, 2);
        if (dir) {
            le(o, 0, 2);
            le(o, 0, 2);
            le(o, 0, 2);
            le(o, 0, 4);
            le(o, at, 4);
        }
        put(o, name, l);
    }
    put(&w->data, deflated ? c : data, cn);
    mz_free(c);
    w->n++;
}

char *zip_bytes(struct zipw *w, size_t *n) {
    u32 at = w->data.n, dn = w->dir.n;
    if (w->dir.b) put(&w->data, w->dir.b, dn);
    le(&w->data, 0x06054b50, 4);
    le(&w->data, 0, 4);
    le(&w->data, w->n, 2);
    le(&w->data, w->n, 2);
    le(&w->data, dn, 4);
    le(&w->data, at, 4);
    le(&w->data, 0, 2);
    char *b = w->data.b;
    *n = w->data.n;
    free(w->dir.b);
    free(w);
    return b;
}

int zip_write(struct zipw *w, const char *path) {
    size_t n;
    char *b = zip_bytes(w, &n);
    int r = write_file(path, b, n), e = errno;
    free(b);
    errno = e;
    return r;
}
