// SPDX-License-Identifier: GPL-3.0-or-later
// The container of Office 97 to 2003 ("compound file"): a small file system inside of a file, with folders and streams.
// A stream that lies in one piece is given out without a copy. Everything in such a file may be damaged or made up, so
// every chain has an end and every place is checked.
#include "ole.h"

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

struct entry {
    char name[100];
    int type, left, right, kid;  // type 1: folder, 2: stream, 5: the root
    u32 start;
    size_t size;
};

struct piece {  // a copy of something that is not in one piece
    struct piece *next;
    int id;
    size_t n;
    u8 b[];
};

struct ole {
    const u8 *b;
    size_t n, ss;  // ss: size of a sector
    u32 *fat;      // the sectors that hold the table
    int nfat;
    struct entry *e;
    int ne;
    bool lost;               // the tree of folders does not lead to anything
    struct cut small, mini;  // the stream with the small ones, its table
    u32 cutoff;
    struct piece *copy;
};

static struct cut sector(const struct ole *o, u32 s) {
    return part_of((struct cut){ o->b, o->n }, ((size_t)s + 1) * o->ss, o->ss);
}

static u32 after(const struct ole *o, u32 s) {
    u32 per = o->ss / 4;
    return s / per < (u32)o->nfat ? g32(sector(o, o->fat[s / per]), s % per * 4) : 0xFFFFFFFE;
}

// the bytes of a chain; size SIZE_MAX: up to its end
static struct cut chain(struct ole *o, u32 start, size_t size, bool small, int id) {
    for (struct piece *p = o->copy; p; p = p->next)
        if (id >= 0 && p->id == id) return (struct cut){ p->b, p->n };
    size_t ss = small ? 64 : o->ss, most = (small ? o->small.n : o->n) / ss + 1, k = 0;
    struct cut all = small ? o->small : part_of((struct cut){ o->b, o->n }, o->ss, SIZE_MAX);
    bool one = true;
    u32 s = start;
    for (; s < 0xFFFFFFFA && k < most && (size == SIZE_MAX || k * ss < size); k++) {
        u32 t = small ? g32(o->mini, (size_t)s * 4) : after(o, s);
        if (small && (size_t)s * 4 + 4 > o->mini.n) t = 0xFFFFFFFE;
        if ((size_t)s * ss >= all.n) break;
        if (t != s + 1 && t < 0xFFFFFFFA) one &= size != SIZE_MAX && (k + 1) * ss >= size;
        s = t;
    }
    size_t n = MIN(size, k * ss);
    if (!n) return (struct cut){ NULL, 0 };
    if (one) return part_of(all, (size_t)start * ss, n);
    struct piece *p = malloc(sizeof(*p) + n);
    if (!p) return (struct cut){ NULL, 0 };
    s = start;
    for (size_t i = 0; i < k; i++) {
        struct cut q = part_of(all, (size_t)s * ss, MIN(ss, n - MIN(n, i * ss)));
        if (i * ss >= n) break;
        size_t want = MIN(ss, n - i * ss);
        memset(p->b + i * ss, 0, want);
        if (q.n) memcpy(p->b + i * ss, q.b, MIN(q.n, want));
        s = small ? g32(o->mini, (size_t)s * 4) : after(o, s);
    }
    p->id = id, p->n = n;
    p->next = o->copy;
    o->copy = p;
    return (struct cut){ p->b, n };
}

static bool leads(const struct ole *o, int i, int *left) {  // there is a stream in the tree below i
    if (i < 0 || i >= o->ne || --*left < 0) return false;
    const struct entry *e = &o->e[i];
    return e->type == 2 || leads(o, e->left, left) || leads(o, e->right, left) ||
        (e->type == 1 && leads(o, e->kid, left));
}

struct ole *ole_open(const u8 *b, size_t n) {
    struct cut h = { b, n };
    if (n < 1024 || g32(h, 0) != 0xE011CFD0 || g32(h, 4) != 0xE11AB1A1) return NULL;
    int shift = g16(h, 30);
    if (shift != 9 && shift != 12) shift = 9;
    struct ole *o = calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->b = b, o->n = n, o->ss = (size_t)1 << shift;
    o->cutoff = g32(h, 56) ? g32(h, 56) : 4096;
    size_t most = n / o->ss / (o->ss / 4) + 2;
    o->fat = calloc(most + 1, sizeof(u32));
    for (int i = 0; i < 109 && (size_t)o->nfat < most; i++)
        if (g32(h, 76 + 4 * i) < 0xFFFFFFFA) o->fat[o->nfat++] = g32(h, 76 + 4 * i);
    u32 d = g32(h, 68);
    for (size_t k = 0; d < 0xFFFFFFFA && k < most && (size_t)o->nfat < most; k++) {
        struct cut c = sector(o, d);
        for (size_t i = 0; i + 1 < o->ss / 4 && (size_t)o->nfat < most; i++)
            if (g32(c, i * 4) < 0xFFFFFFFA && i * 4 + 4 <= c.n) o->fat[o->nfat++] = g32(c, i * 4);
        d = c.n == o->ss ? g32(c, o->ss - 4) : 0xFFFFFFFE;
    }
    struct cut dir = chain(o, g32(h, 48), SIZE_MAX, false, -1);
    o->ne = MIN(dir.n / 128, 20000);
    o->e = calloc(o->ne + 1, sizeof(*o->e));
    for (int i = 0; i < o->ne; i++) {
        struct cut c = part_of(dir, (size_t)i * 128, 128);
        struct entry *e = &o->e[i];
        int l = MIN((int)g16(c, 64) / 2 - 1, 31);
        char *s = u16_text(c, 0, MAX(l, 0));
        snprintf(e->name, sizeof(e->name), "%s", s);
        free(s);
        e->type = g8(c, 66), e->left = g32(c, 68), e->right = g32(c, 72), e->kid = g32(c, 76);
        e->start = g32(c, 116), e->size = g32(c, 120);
    }
    if (!o->ne) {
        ole_close(o);
        return NULL;
    }
    int left = 5000;
    o->lost = !leads(o, o->e[0].kid, &left);
    o->mini = chain(o, g32(h, 60), SIZE_MAX, false, -1);
    o->small = chain(o, o->e[0].start, o->e[0].size, false, -1);
    return o;
}

void ole_close(struct ole *o) {
    if (!o) return;
    for (struct piece *p = o->copy, *q; p; p = q) q = p->next, free(p);
    free(o->fat), free(o->e), free(o);
}

static int named(const struct ole *o, int i, const char *s, int n, int *left) {  // in the tree below i
    if (i < 0 || i >= o->ne || --*left < 0) return -1;
    const struct entry *e = &o->e[i];
    if (e->type && (int)strlen(e->name) == n && !strncasecmp(e->name, s, n)) return i;
    int k = named(o, e->left, s, n, left);
    return k >= 0 ? k : named(o, e->right, s, n, left);
}

struct cut ole_get(struct ole *o, const char *path) {
    int at = 0;
    while (*path) {
        int n = strcspn(path, "/"), left = 5000;
        at = named(o, o->e[at].kid, path, n, &left);
        if (at < 0 && !path[n] && o->lost)  // anything with this name
            for (int i = 0; i < o->ne && at < 0; i++)
                if (o->e[i].type == 2 && (int)strlen(o->e[i].name) == n && !strncasecmp(o->e[i].name, path, n)) at = i;
        if (at < 0) return (struct cut){ NULL, 0 };
        path += n + (path[n] == '/');
    }
    const struct entry *e = &o->e[at];
    if (e->type != 2) return (struct cut){ NULL, 0 };
    return chain(o, e->start, e->size, e->size < o->cutoff, at);
}

int ole_kind(const u8 *b, size_t n) {
    struct ole *o = ole_open(b, n);
    if (!o) return CG_NONE;
    int g = ole_get(o, "PowerPoint Document").n            ? CG_SLIDES
        : ole_get(o, "WordDocument").n                     ? CG_TEXT
        : ole_get(o, "Workbook").n || ole_get(o, "Book").n ? CG_TABLE
                                                           : CG_NONE;
    ole_close(o);
    return g;
}

char *u16_text(struct cut c, size_t at, int n) {
    char *o = malloc(MAX(n, 0) * 3 + 1);
    int k = 0;
    for (int i = 0; i < n && at + 2 * (size_t)i + 2 <= c.n; i++) {
        u32 u = g16(c, at + 2 * (size_t)i), v;
        if (!u) break;
        if (u >= 0xD800 && u < 0xDC00 && (v = g16(c, at + 2 * (size_t)i + 2)) >= 0xDC00 && v < 0xE000)
            u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00), i++;
        else if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
        k += utf8_put(o + k, u);
    }
    o[k] = 0;
    return o;
}

void ole_info(struct ole *o, char *title, int tn, char *author, int an) {
    struct cut c = ole_get(o, "\005SummaryInformation");
    struct cut s = part_of(c, g32(c, 44), SIZE_MAX);
    int cp = 1252, n = MIN(g32(s, 4), 200);
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < n; i++) {
            u32 id = g32(s, 8 + 8 * i), at = g32(s, 12 + 8 * i), kind = g32(s, at);
            if (!round) {
                if (id == 1 && kind == 2) cp = g16(s, at + 4);
                continue;
            }
            char *to = id == 2 ? title : id == 4 ? author : NULL;
            if (!to || (kind != 30 && kind != 31)) continue;
            int l = MIN(g32(s, at + 4), 2000);
            struct cut p = part_of(s, at + 8, kind == 31 || cp == 1200 ? l * 2 : l);
            char *t;
            if (kind == 31 || cp == 1200) t = u16_text(p, 0, kind == 31 ? l : l / 2);
            else if (cp == 65001) t = strndup((const char *)(p.n ? p.b : (const u8 *)""), p.n);
            else t = cp_text(cp, p.b, strnlen((const char *)(p.n ? p.b : (const u8 *)""), p.n));
            const char *q = t;
            while (*q == ' ') q++;
            snprintf(to, id == 2 ? tn : an, "%s", q);
            free(t);
        }
}

// ---- records ------------------------------------------------------------------------------------
bool orec_next(struct cut *c, struct orec *r) {
    if (c->n < 8) return false;
    u32 v = g16(*c, 0), n = g32(*c, 4);
    r->ver = v & 15, r->inst = v >> 4, r->type = g16(*c, 2);
    r->c = part_of(*c, 8, n);
    size_t go = 8 + (size_t)r->c.n;
    c->b += go, c->n -= go;
    return true;
}

bool orec_find(struct cut c, int type, struct orec *r) {
    while (orec_next(&c, r))
        if (r->type == type) return true;
    return false;
}

static u8 *unpack(struct cut c, size_t most, size_t *n) {  // most: how large it is, says the file
    u8 *o = c.n && most && most <= 64 << 20 ? malloc(most) : NULL;
    if (!o) return NULL;
    size_t m = tinfl_decompress_mem_to_mem(o, most, c.b, c.n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (m == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || !m) {
        free(o);
        return NULL;
    }
    *n = m;
    return o;
}

u8 *art_file(struct cut b, size_t *n, char ext[8]) {
    struct orec r;
    *n = 0;
    if (!orec_next(&b, &r)) return NULL;
    if (r.type == 0xF007) {  // a description, the picture itself follows
        struct cut in = part_of(r.c, 36 + g8(r.c, 33), SIZE_MAX);
        return in.n > 8 && g16(in, 2) != 0xF007 ? art_file(in, n, ext) : NULL;
    }
    size_t ids = 16 * (1 + (r.inst & 1));
    u8 *o;
    switch (r.type) {
    case 0xF01A:
    case 0xF01B: {  // drawings for Windows
        struct cut h = part_of(r.c, ids, 34), q = part_of(r.c, ids + 34, SIZE_MAX);
        strcpy(ext, r.type == 0xF01A ? "emf" : "wmf");
        if (!q.n) return NULL;
        if (!g8(h, 32)) {
            if ((o = unpack(q, g32(h, 0), n)) || g16(q, 0) == 0x9C78) return o;
        }
        o = malloc(q.n);
        memcpy(o, q.b, *n = q.n);
        return o;
    }
    case 0xF01D:
    case 0xF02A:
    case 0xF01E:
    case 0xF029: {
        struct cut q = part_of(r.c, ids + 1, SIZE_MAX);
        strcpy(ext, r.type == 0xF01E ? "png" : r.type == 0xF029 ? "tif" : "jpg");
        if (q.n < 8) return NULL;
        // some programs forget the second number or write it although it is not announced
        if (r.type == 0xF01E && memcmp(q.b, "\x89PNG", 4)) {
            const u8 *p = memmem(r.c.b, MIN(r.c.n, 60), "\x89PNG", 4);
            if (p) q = part_of(r.c, p - r.c.b, SIZE_MAX);
        }
        if ((r.type == 0xF01D || r.type == 0xF02A) && memcmp(q.b, "\xFF\xD8", 2)) {
            const u8 *p = memmem(r.c.b, MIN(r.c.n, 60), "\xFF\xD8\xFF", 3);
            if (p) q = part_of(r.c, p - r.c.b, SIZE_MAX);
        }
        o = malloc(q.n);
        memcpy(o, q.b, *n = q.n);
        return o;
    }
    case 0xF01F: {  // a bitmap without the header of its file
        struct cut q = part_of(r.c, ids + 1, SIZE_MAX);
        u32 hs = g32(q, 0), bits = hs == 12 ? g16(q, 10) : g16(q, 14), used = hs == 12 ? 0 : g32(q, 32),
            pack = hs == 12 ? 0 : g32(q, 16);
        if (q.n < 16 || hs > 200) return NULL;
        u32 pal = (bits <= 8            ? (used && used <= 256 ? used : 1u << bits)
                          : used <= 256 ? used
                                        : 0) *
                (hs == 12 ? 3 : 4) +
            (pack == 3 && hs == 40 ? 12 : 0);
        o = calloc(1, q.n + 14);
        u32 size = q.n + 14, at = 14 + hs + pal;
        memcpy(o, "BM", 2), memcpy(o + 2, &size, 4), memcpy(o + 10, &at, 4), memcpy(o + 14, q.b, q.n);
        *n = size;
        strcpy(ext, "bmp");
        return o;
    }
    }
    return NULL;
}

bool art_ext(struct cut b, char ext[8]) {  // what kind of file art_file() will make of it
    struct orec r;
    if (!orec_next(&b, &r)) return false;
    if (r.type == 0xF007) return art_ext(part_of(r.c, 36 + g8(r.c, 33), SIZE_MAX), ext);
    const char *e = r.type == 0xF01A           ? "emf"
        : r.type == 0xF01B                     ? "wmf"
        : r.type == 0xF01E                     ? "png"
        : r.type == 0xF01F                     ? "bmp"
        : r.type == 0xF029                     ? "tif"
        : r.type == 0xF01D || r.type == 0xF02A ? "jpg"
                                               : NULL;
    if (e) strcpy(ext, e);
    return e;
}

bool art_name(const struct arts *s, u32 no, char ext[8]) {
    struct cut c = s->store;
    struct orec r;
    for (u32 i = 1; orec_next(&c, &r); i++) {
        if (i < no) continue;
        struct cut all = { r.c.b - 8, r.c.n + 8 };
        if (art_ext(all, ext)) return true;
        return r.type == 0xF007 && g32(r.c, 28) != 0xFFFFFFFF && g32(r.c, 24) &&
            art_ext(part_of(s->more, g32(r.c, 28), SIZE_MAX), ext);
    }
    return false;
}

u8 *art_at(const struct arts *s, int no, size_t *n, char ext[8]) {
    struct cut c = s->store;
    struct orec r;
    *n = 0;
    for (int i = 1; orec_next(&c, &r); i++) {
        if (i < no) continue;
        size_t len = r.c.n + 8;
        if (r.type != 0xF007) return art_file((struct cut){ r.c.b - 8, len }, n, ext);
        u8 *o = art_file((struct cut){ r.c.b - 8, len }, n, ext);
        if (o) return o;
        u32 at = g32(r.c, 28);
        return at != 0xFFFFFFFF && g32(r.c, 24) ? art_file(part_of(s->more, at, SIZE_MAX), n, ext) : NULL;
    }
    return NULL;
}

// ---- properties of shapes -----------------------------------------------------------------------
bool prop_get(const struct props *p, int id, u32 *v) {
    for (int i = 0; i < p->n && 6 * (size_t)i + 6 <= p->c.n; i++) {
        u32 k = g16(p->c, 6 * i);
        if ((int)(k & 0x3FFF) == id) {
            *v = g32(p->c, 6 * i + 2);
            return true;
        }
    }
    return false;
}

struct cut prop_data(const struct props *p, int id) {
    size_t at = 6 * (size_t)p->n;
    for (int i = 0; i < p->n && 6 * (size_t)i + 6 <= p->c.n; i++) {
        u32 k = g16(p->c, 6 * i), n = g32(p->c, 6 * i + 2);
        if (!(k & 0x8000)) continue;
        int no = k & 0x3FFF, each = g16(p->c, at + 4);
        // lists begin with 6 bytes about themselves, which many programs forget to count
        if ((no == 0x145 || no == 0x146 || no == 0x151 || (no >= 0x155 && no <= 0x157) || no == 0x197 || no == 0x383 ||
                no == 0x3A0) &&
            n && n == g16(p->c, at) * (each == 0xFFF0 ? 4u : (u32)each))
            n += 6;
        if (no == id) return part_of(p->c, at, n);
        at += n;
    }
    return (struct cut){ NULL, 0 };
}
