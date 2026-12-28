// SPDX-License-Identifier: GPL-3.0-or-later
// A small JSON reader, see json.h.
#include "json.h"

#include <stdlib.h>
#include <string.h>

enum { BLOCK = 512, DEEP = 60 };
struct block {
    struct block *next;
    int n;
    struct js v[BLOCK];
};
struct reader {
    char *p;
    struct block *b;
    bool bad;
};
struct root {  // the first value and where all of them lie
    struct js v;
    struct block *b;
};

static struct js *fresh(struct reader *r) {
    if (!r->b || r->b->n == BLOCK) {
        struct block *b = malloc(sizeof(*b));
        if (!b) return r->bad = true, NULL;
        b->next = r->b, b->n = 0, r->b = b;
    }
    struct js *v = &r->b->v[r->b->n++];
    memset(v, 0, sizeof(*v));
    return v;
}

static void space(struct reader *r) {
    while (*r->p == ' ' || *r->p == '\n' || *r->p == '\r' || *r->p == '\t') r->p++;
}

static int hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
        if (d < 0) return -1;
        v = v << 4 | d;
    }
    return v;
}

static const char *string(struct reader *r) {
    char *o = ++r->p, *s = o;
    for (;;) {
        unsigned char c = *r->p;
        if (!c) return r->bad = true, "";
        r->p++;
        if (c == '"') break;
        if (c != '\\') {
            *o++ = c;
            continue;
        }
        c = *r->p;
        if (!c) return r->bad = true, "";
        r->p++;
        if (c == 'n') *o++ = '\n';
        else if (c == 't') *o++ = '\t';
        else if (c == 'r') *o++ = '\r';
        else if (c == 'b' || c == 'f') *o++ = ' ';
        else if (c == 'u') {
            int u = hex4(r->p);
            if (u < 0) return r->bad = true, "";
            r->p += 4;
            unsigned cp = u;
            if (u >= 0xD800 && u < 0xDC00 && r->p[0] == '\\' && r->p[1] == 'u') {
                int l = hex4(r->p + 2);
                if (l >= 0xDC00 && l < 0xE000) cp = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00), r->p += 6;
            }
            if (cp == 0) cp = ' ';
            if (cp < 0x80) *o++ = cp;
            else if (cp < 0x800) *o++ = 0xC0 | cp >> 6, *o++ = 0x80 | (cp & 63);
            else if (cp < 0x10000) *o++ = 0xE0 | cp >> 12, *o++ = 0x80 | (cp >> 6 & 63), *o++ = 0x80 | (cp & 63);
            else
                *o++ = 0xF0 | cp >> 18, *o++ = 0x80 | (cp >> 12 & 63), *o++ = 0x80 | (cp >> 6 & 63),
                *o++ = 0x80 | (cp & 63);
        } else *o++ = c;
    }
    *o = 0;
    return s;
}

static void value(struct reader *r, struct js *v, int deep) {
    space(r);
    char c = *r->p;
    if (deep > DEEP) {
        r->bad = true;
    } else if (c == '"') {
        v->type = JS_STR, v->s = string(r);
    } else if (c == '{' || c == '[') {
        char end = c == '{' ? '}' : ']';
        struct js *last = NULL;
        v->type = c == '{' ? JS_OBJ : JS_LIST, r->p++;
        for (space(r); !r->bad && *r->p != end;) {
            const char *k = NULL;
            if (c == '{') {
                if (*r->p != '"') {
                    r->bad = true;
                    return;
                }
                k = string(r), space(r);
                if (*r->p != ':') {
                    r->bad = true;
                    return;
                }
                r->p++;
            }
            struct js *q = fresh(r);
            if (!q) return;
            q->key = k, value(r, q, deep + 1);
            if (last) last->next = q;
            else v->first = q;
            last = q, v->n++;
            space(r);
            if (*r->p == ',') r->p++, space(r);
            else if (*r->p != end) r->bad = true;
        }
        if (!r->bad) r->p++;
    } else if (!strncmp(r->p, "true", 4)) v->type = JS_TRUE, v->num = 1, r->p += 4;
    else if (!strncmp(r->p, "false", 5)) v->type = JS_FALSE, r->p += 5;
    else if (!strncmp(r->p, "null", 4)) v->type = JS_NULL, r->p += 4;
    else {
        char *e;
        if (c != '-' && (c < '0' || c > '9')) {
            r->bad = true;
            return;
        }
        v->type = JS_NUM, v->num = strtod(r->p, &e);
        if (e == r->p) r->bad = true;
        r->p = e;
    }
}

struct js *js_read(char *text) {
    struct reader r = { .p = text };
    struct root *o = calloc(1, sizeof(*o));
    if (!o) return NULL;
    value(&r, &o->v, 0);
    o->b = r.b;
    if (r.bad) return js_free(&o->v), NULL;
    return &o->v;
}

void js_free(struct js *root) {
    struct root *o = (struct root *)root;
    for (struct block *b = o ? o->b : NULL, *n; b; b = n) n = b->next, free(b);
    free(o);
}

const struct js *js_get(const struct js *o, const char *path) {
    while (o && *path) {
        size_t n = strcspn(path, ".");
        const struct js *q = o->first;
        if (o->type == JS_LIST) {
            int i = atoi(path);
            while (q && i-- > 0) q = q->next;
        } else {
            while (q && !(q->key && strlen(q->key) == n && !memcmp(q->key, path, n))) q = q->next;
        }
        o = q, path += n;
        if (*path) path++;
    }
    return o;
}

const char *js_str(const struct js *o, const char *path) {
    const struct js *q = js_get(o, path);
    return q && q->type == JS_STR ? q->s : "";
}

double js_num(const struct js *o, const char *path) {
    const struct js *q = js_get(o, path);
    return !q ? 0 : q->type == JS_STR ? strtod(q->s, NULL) : q->num;
}
