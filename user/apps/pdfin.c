// SPDX-License-Identifier: GPL-3.0-or-later
// Reads PDF files, see pdfin.h: objects, the table that says where they are (repaired when it is wrong), the filters of
// streams, passwords, pages.
#include "pdfin.h"
#include <bearssl.h>
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"

const struct obj pd_nil = { O_NULL, 0, { 0 } };

// ---- memory ---------------------------------------------------------------------------------------------------------
struct mblk {
    struct mblk *next;
    size_t cap;
    u8 b[];
};

void *mem_get(struct mem *m, size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (!m->b || m->used + n > m->b->cap) {
        size_t cap = MAX(n, 4000);
        struct mblk *b = malloc(sizeof(*b) + cap);
        if (!b) abort();
        b->next = m->b, b->cap = cap, m->b = b, m->used = 0, m->all += cap;
    }
    void *p = m->b->b + m->used;
    m->used += n;
    return p;
}

void mem_free(struct mem *m) {
    for (struct mblk *b = m->b, *n; b; b = n) n = b->next, free(b);
    memset(m, 0, sizeof(*m));
}

void mem_reset(struct mem *m) {
    if (!m->b) return;
    if (m->b->next || m->b->cap > 65536) mem_free(m);
    m->used = 0;
}

static char *mem_str(struct mem *m, const char *s, size_t n) {
    char *p = mem_get(m, n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

// ---- flows ----------------------------------------------------------------------------------------------------------
int flow_all(struct flow *f, u8 *b, int n) {
    int k = 0;
    while (k < n) {
        int r = f->read(f, b + k, n - k);
        if (r <= 0) break;
        k += r;
    }
    return k;
}

void flow_close(struct flow *f) {
    if (!f) return;
    struct flow *s = f->src;
    if (f->close) f->close(f);
    free(f);
    flow_close(s);
}

struct bytes {  // one byte after the other from a flow
    struct flow *src;
    int at, n;
    u8 b[1024];
};

static inline int bget(struct bytes *b) {
    if (b->at >= b->n) {
        b->n = b->src->read(b->src, b->b, sizeof(b->b));
        b->at = 0;
        if (b->n <= 0) return b->n = 0, -1;
    }
    return b->b[b->at++];
}

struct ffile {
    struct flow f;
    int fd;
    i64 at, left;
};

static int file_read(struct flow *f, u8 *b, int n) {
    struct ffile *s = (void *)f;
    n = MIN(n, s->left);
    if (n <= 0) return 0;
    ssize_t r = pread(s->fd, b, n, s->at);
    if (r <= 0) return 0;
    s->at += r, s->left -= r;
    return r;
}

struct fmem {
    struct flow f;
    const u8 *p;
    size_t left;
};

static int mem_read(struct flow *f, u8 *b, int n) {
    struct fmem *s = (void *)f;
    n = MIN((size_t)n, s->left);
    memcpy(b, s->p, n);
    s->p += n, s->left -= n;
    return n;
}

struct frc4 {
    struct flow f;
    u8 s[256], i, j;
};

static void rc4_key(u8 *s, const u8 *key, int kn) {
    for (int i = 0; i < 256; i++) s[i] = i;
    for (int i = 0, j = 0; i < 256; i++) {
        j = (j + s[i] + key[i % kn]) & 255;
        u8 t = s[i];
        s[i] = s[j], s[j] = t;
    }
}

static int rc4_read(struct flow *f, u8 *b, int n) {
    struct frc4 *r = (void *)f;
    n = f->src->read(f->src, b, n);
    for (int k = 0; k < n; k++) {
        r->j += r->s[++r->i];
        u8 t = r->s[r->i];
        r->s[r->i] = r->s[r->j], r->s[r->j] = t;
        b[k] ^= r->s[(u8)(r->s[r->i] + r->s[r->j])];
    }
    return n;
}

void pd_rc4_key(struct prc4 *r, const u8 *key, int kn) { rc4_key(r->s, key, kn), r->i = r->j = 0; }

void pd_rc4_run(struct prc4 *r, const u8 *in, u8 *out, size_t n) {
    for (size_t k = 0; k < n; k++) {
        u8 t = r->s[++r->i];
        r->j += t;
        r->s[r->i] = r->s[r->j], r->s[r->j] = t;
        out[k] = in[k] ^ r->s[(u8)(r->s[r->i] + t)];
    }
}

void pd_rc4(const u8 *key, int kn, const u8 *in, u8 *out, size_t n) {
    u8 s[256], i = 0, j = 0;
    rc4_key(s, key, kn);
    for (size_t k = 0; k < n; k++) {
        j += s[++i];
        u8 t = s[i];
        s[i] = s[j], s[j] = t;
        out[k] = in[k] ^ s[(u8)(s[i] + s[j])];
    }
}

struct faes {
    struct flow f;
    br_aes_ct64_cbcdec_keys k;
    u8 iv[16], b[16 + 1024];
    int at, n, kept;  // b[at..n) is ready; the block behind it is kept, it may be the last one, which ends with filling
    bool begun, end;
};

static int aes_read(struct flow *f, u8 *b, int n) {
    struct faes *a = (void *)f;
    if (!a->begun) {
        a->begun = true;
        if (flow_all(f->src, a->iv, 16) < 16) a->end = true;
    }
    while (a->at >= a->n) {
        if (a->end) return 0;
        if (a->kept) memmove(a->b, a->b + a->n, 16);
        int k = flow_all(f->src, a->b + a->kept, 1024);
        a->end = k < 1024;
        k &= ~15;
        if (k) br_aes_ct64_cbcdec_run(&a->k, a->iv, a->b + a->kept, k);
        int all = a->kept + k;
        a->at = 0;
        if (a->end) {
            int pad = all ? a->b[all - 1] : 0;
            a->n = pad >= 1 && pad <= 16 && pad <= all ? all - pad : all;
            a->kept = 0;
        } else a->n = all - 16, a->kept = 16;
    }
    n = MIN(n, a->n - a->at);
    memcpy(b, a->b + a->at, n);
    a->at += n;
    return n;
}

struct fflate {
    struct flow f;
    tinfl_decompressor z;
    u8 in[2048], out[TINFL_LZ_DICT_SIZE];
    size_t at, n, from, to, pos;  // in: at..n; out: from..to is ready, pos is where it goes on
    bool end, raw, any;
};

static int flate_read(struct flow *f, u8 *b, int n) {
    struct fflate *z = (void *)f;
    while (z->from == z->to) {
        if (z->end) return 0;
        bool last = false;
        if (z->at == z->n) {
            int k = f->src->read(f->src, z->in, sizeof(z->in));
            z->at = 0, z->n = MAX(k, 0);
            last = k <= 0;
        }
        if (!z->any && z->n) {  // some programs leave the head of the stream out
            z->any = true;
            z->raw = z->n >= 2 && ((z->in[0] & 15) != 8 || (z->in[0] << 8 | z->in[1]) % 31);
        }
        size_t in = z->n - z->at, out = sizeof(z->out) - z->pos;
        tinfl_status st = tinfl_decompress(&z->z, z->in + z->at, &in, z->out, z->out + z->pos, &out,
            (z->raw ? 0 : TINFL_FLAG_PARSE_ZLIB_HEADER) | (last ? 0 : TINFL_FLAG_HAS_MORE_INPUT));
        z->at += in;
        z->from = z->pos, z->to = z->pos + out;
        z->pos = (z->pos + out) & (sizeof(z->out) - 1);
        if (st <= TINFL_STATUS_DONE || (last && !out)) z->end = true;
    }
    n = MIN((size_t)n, z->to - z->from);
    memcpy(b, z->out + z->from, n);
    z->from += n;
    return n;
}

struct flzw {
    struct flow f;
    struct bytes in;
    u16 prev[4096];
    u8 last[4096], stack[4097];
    int bits, next, old, sp, first, early;
    u32 buf;
    int have;
    bool end;
};

static int lzw_read(struct flow *f, u8 *b, int n) {
    struct flzw *z = (void *)f;
    int k = 0;
    while (k < n) {
        if (z->sp) {
            b[k++] = z->stack[--z->sp];
            continue;
        }
        if (z->end) break;
        while (z->have < z->bits) {
            int c = bget(&z->in);
            if (c < 0) break;
            z->buf = z->buf << 8 | c, z->have += 8;
        }
        if (z->have < z->bits) {
            z->end = true;
            break;
        }
        int code = z->buf >> (z->have - z->bits) & ((1 << z->bits) - 1), c = code;
        z->have -= z->bits;
        if (code == 257) z->end = true;
        else if (code == 256) z->bits = 9, z->next = 258, z->old = -1;
        else if (z->old < 0) {
            if (code > 255) z->end = true;
            else z->first = z->old = code, b[k++] = code;
        } else {
            if (code > z->next) {
                z->end = true;
                break;
            }
            if (code == z->next) z->stack[z->sp++] = z->first, c = z->old;
            for (; c > 257 && z->sp < 4096; c = z->prev[c]) z->stack[z->sp++] = z->last[c];
            z->first = c & 255;
            z->stack[z->sp++] = z->first;
            if (z->next < 4096) z->prev[z->next] = z->old, z->last[z->next++] = z->first;
            z->old = code;
            if (z->next + z->early >= 1 << z->bits && z->bits < 12) z->bits++;
        }
    }
    return k;
}

struct ftext {  // ASCII85, ASCIIHex, RunLength
    struct flow f;
    struct bytes in;
    int kind, n, at, run, rep;
    u8 b[4];
    bool end;
};

static int text_byte(struct ftext *t) {
    if (t->at < t->n) return t->b[t->at++];
    if (t->end) return -1;
    if (t->kind == 'R') {
        while (!t->run) {
            int c = bget(&t->in);
            if (c < 0 || c == 128) return t->end = true, -1;
            if (c < 128) t->run = c + 1, t->rep = -1;
            else t->run = 257 - c, t->rep = bget(&t->in);
        }
        t->run--;
        int c = t->rep >= 0 ? t->rep : bget(&t->in);
        if (c < 0) t->end = true;
        return c;
    }
    int k = 0, c = 0;
    u32 v = 0;
    if (t->kind == 'H') {
        while (k < 2) {
            c = bget(&t->in);
            if (c < 0 || c == '>') {
                t->end = true;
                break;
            }
            int h = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
            if (h >= 0) v = v << 4 | h, k++;
        }
        return k == 2 ? (int)v : k ? (int)v << 4 : -1;
    }
    while (k < 5) {
        c = bget(&t->in);
        if (c < 0 || c == '~') {
            t->end = true;
            break;
        }
        if (c == 'z' && !k) {
            memset(t->b, 0, 4);
            t->n = 4, t->at = 1;
            return 0;
        }
        if (c >= '!' && c <= 'u') v = v * 85 + (c - '!'), k++;
    }
    if (k < 2) return -1;
    t->n = k - 1, t->at = 1;
    for (int i = k; i < 5; i++) v = v * 85 + 84;
    for (int i = 0; i < 4; i++) t->b[i] = v >> (24 - 8 * i);
    return t->b[0];
}

static int text_read(struct flow *f, u8 *b, int n) {
    struct ftext *t = (void *)f;
    int k = 0;
    for (int c; k < n && (c = text_byte(t)) >= 0;) b[k++] = c;
    return k;
}

struct fpred {  // the differences to the pixels around are stored
    struct flow f;
    int kind, colors, bits, bpp, row, at, n;
    u8 *now, *was;
};

static void pred_close(struct flow *f) {
    struct fpred *p = (void *)f;
    free(p->now), free(p->was);
}

static bool pred_row(struct fpred *p) {
    if (p->kind >= 10) {
        u8 how;
        if (flow_all(p->f.src, &how, 1) < 1) return false;
        u8 *t = p->was;
        p->was = p->now, p->now = t;
        int n = flow_all(p->f.src, p->now, p->row), b = p->bpp;
        if (n <= 0) return false;
        memset(p->now + n, 0, p->row - n);
        u8 *o = p->now, *u = p->was;
        for (int i = 0; i < p->row; i++) {
            int l = i >= b ? o[i - b] : 0, ul = i >= b ? u[i - b] : 0;
            if (how == 1) o[i] += l;
            else if (how == 2) o[i] += u[i];
            else if (how == 3) o[i] += (l + u[i]) / 2;
            else if (how == 4) {
                int q = l + u[i] - ul, pa = abs(q - l), pb = abs(q - u[i]), pc = abs(q - ul);
                o[i] += pa <= pb && pa <= pc ? l : pb <= pc ? u[i] : ul;
            }
        }
        p->n = n;
        return true;
    }
    int n = flow_all(p->f.src, p->now, p->row);
    if (n <= 0) return false;
    p->n = n;
    if (p->bits == 8)
        for (int i = p->colors; i < n; i++) p->now[i] += p->now[i - p->colors];
    else if (p->bits == 16)
        for (int i = p->colors * 2; i + 1 < n; i += 2) {
            int v = (p->now[i] << 8 | p->now[i + 1]) + (p->now[i - p->colors * 2] << 8 | p->now[i - p->colors * 2 + 1]);
            p->now[i] = v >> 8, p->now[i + 1] = v;
        }
    else {
        int all = p->row * 8 / p->bits, mask = (1 << p->bits) - 1;
        for (int i = p->colors; i < all; i++) {
#define AT(k) (p->now[(k) * p->bits / 8] >> (8 - p->bits - (k) * p->bits % 8) & mask)
            int v = (AT(i) + AT(i - p->colors)) & mask, s = 8 - p->bits - i * p->bits % 8;
            p->now[i * p->bits / 8] = (p->now[i * p->bits / 8] & ~(mask << s)) | v << s;
#undef AT
        }
    }
    return true;
}

static int pred_read(struct flow *f, u8 *b, int n) {
    struct fpred *p = (void *)f;
    if (p->at >= p->n) {
        p->at = 0, p->n = 0;
        if (!pred_row(p)) return 0;
    }
    n = MIN(n, p->n - p->at);
    memcpy(b, p->now + p->at, n);
    p->at += n;
    return n;
}

// ---- words ----------------------------------------------------------------------------------------------------------
static bool white(int c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || !c; }
static bool special(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' ||
        c == '%';
}

void lex_mem(struct lex *l, struct pdfin *d, struct mem *m, const void *p, size_t n) {
    memset(l, 0, sizeof(*l));
    l->d = d, l->m = m, l->p = p, l->e = l->p + n, l->all = true, l->count = n;
}

void lex_flow(struct lex *l, struct pdfin *d, struct mem *m, struct flow *f) {
    memset(l, 0, sizeof(*l));
    l->d = d, l->m = m, l->f = f, l->cap = 4096;
    l->buf = malloc(l->cap + 1);
    if (!l->buf) abort();
    l->p = l->e = l->buf + 1;
}

static void lex_file(struct lex *l, struct pdfin *d, struct mem *m, i64 at) {
    lex_flow(l, d, m, NULL);
    l->at = at;
    l->cap = 1024;
}

void lex_done(struct lex *l) {
    free(l->buf), free(l->v);
    l->buf = NULL, l->v = NULL;
}

static int more(struct lex *l) {
    if (l->all) return -1;
    if (l->e > l->buf + 1) l->buf[0] = l->e[-1];  // one byte can be given back
    int n = l->f ? l->f->read(l->f, l->buf + 1, l->cap) : (int)pread(l->d->fd, l->buf + 1, l->cap, l->at);
    if (n <= 0) return -1;
    l->p = l->buf + 1, l->e = l->p + n, l->at += n, l->count += n;
    return *l->p++;
}

static inline int get(struct lex *l) { return l->p < l->e ? *l->p++ : more(l); }
int lex_byte(struct lex *l) { return get(l); }
i64 lex_pos(const struct lex *l) { return l->count - (l->e - l->p); }
static i64 file_pos(const struct lex *l) { return l->at - (l->e - l->p); }

static void push(struct lex *l, struct obj o) {
    if (l->nv == l->cv) {
        l->cv = l->cv ? l->cv * 2 : 32;
        l->v = realloc(l->v, l->cv * sizeof(*l->v));
        if (!l->v) abort();
    }
    l->v[l->nv++] = o;
}

static int hexval(int c) {
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

static struct obj text_obj(struct lex *l, char *b, int n) {
    if (l->num && l->d->cr && !l->d->cr->str_none) {  // written with a key
        const struct crypt *c = l->d->cr;
        u8 key[32];
        int k = pd_objkey(c, l->num, l->gen, c->str_aes, key);
        if (!c->str_aes) pd_rc4(key, k, (u8 *)b, (u8 *)b, n);
        else if (n >= 32) {
            br_aes_ct64_cbcdec_keys a;
            br_aes_ct64_cbcdec_init(&a, key, k);
            br_aes_ct64_cbcdec_run(&a, b, b + 16, (n - 16) & ~15);
            n = (n - 16) & ~15;
            memmove(b, b + 16, n);
            int pad = (u8)b[n - 1];
            if (pad >= 1 && pad <= 16) n -= pad;
        } else n = 0;
    }
    struct obj o = { O_STR, n, { .s = mem_str(l->m, b, n) } };
    return o;
}

static struct obj text_token(struct lex *l, bool hex) {
    int cap = 128, n = 0, c;
    char small[128], *b = small;
#define PUT(v)                         \
    do {                               \
        if (n == cap) {                \
            char *t = malloc(cap * 2); \
            if (!t) abort();           \
            memcpy(t, b, n);           \
            if (b != small) free(b);   \
            b = t, cap *= 2;           \
        }                              \
        b[n++] = (char)(v);            \
    } while (0)
    if (hex) {
        int hi = -1;
        while ((c = get(l)) >= 0 && c != '>') {
            int h = hexval(c);
            if (h < 0) continue;
            if (hi < 0) hi = h;
            else {
                PUT(hi << 4 | h);
                hi = -1;
            }
        }
        if (hi >= 0) PUT(hi << 4);
    } else
        for (int deep = 1; (c = get(l)) >= 0;) {
            if (c == '(') deep++;
            if (c == ')' && !--deep) break;
            if (c == '\\') {
                c = get(l);
                if (c < 0) break;
                if (c >= '0' && c <= '7') {
                    int v = c - '0';
                    for (int k = 0; k < 2; k++) {
                        c = get(l);
                        if (c < '0' || c > '7') {
                            if (c >= 0) l->p--;
                            break;
                        }
                        v = v * 8 + c - '0';
                    }
                    PUT(v);
                    continue;
                }
                if (c == '\r') {
                    c = get(l);
                    if (c >= 0 && c != '\n') l->p--;
                    continue;
                }
                if (c == '\n') continue;
                static const char F[] = "n\nr\rt\tb\bf\f";
                for (int k = 0; k < 10; k += 2)
                    if (c == F[k]) {
                        c = F[k + 1];
                        break;
                    }
            } else if (c == '\r') {  // every end of a line counts as \n
                c = get(l);
                if (c >= 0 && c != '\n') l->p--;
                c = '\n';
            }
            PUT(c);
        }
#undef PUT
    struct obj o = text_obj(l, b, n);
    if (b != small) free(b);
    return o;
}

static struct obj number(struct lex *l, int c) {
    double v = 0, k = 0;
    bool neg = false, any = false;
    while (c == '-' || c == '+') neg |= c == '-', c = get(l);
    for (; c >= 0; c = get(l)) {
        if (c >= '0' && c <= '9') {
            any = true;
            if (k) v += (c - '0') * k, k /= 10;
            else if (v < 1e15) v = v * 10 + c - '0';
        } else if (c == '.' && !k) k = .1;
        else if (c == '-' && any) {  // "12-34": some programs write this
            while ((c = get(l)) >= '0' && c <= '9');
            break;
        } else break;
    }
    if (c >= 0) l->p--;
    return (struct obj){ O_NUM, 0, { .v = neg ? -v : v } };
}

static struct obj token(struct lex *l, int deep) {
    int c;
    do {
        while (white(c = get(l)));
        if (c == '%')
            while ((c = get(l)) >= 0 && c != '\n' && c != '\r');
    } while (white(c));
    if (c < 0) return (struct obj){ O_KEY, -1, { .s = "" } };
    if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+') return number(l, c);
    if (c == '/') {
        char b[256];
        int n = 0;
        while ((c = get(l)) >= 0 && !white(c) && !special(c)) {
            if (c == '#') {
                int a = get(l), e = a >= 0 && hexval(a) >= 0 ? get(l) : -1;
                if (e >= 0 && hexval(e) >= 0) c = hexval(a) << 4 | hexval(e);
                else {
                    if (n < 255) b[n++] = '#';
                    if (a >= 0 && hexval(a) >= 0 && e >= 0) {
                        if (n < 255) b[n++] = a;
                        l->p--;
                    } else if (a >= 0) l->p--;
                    continue;
                }
            }
            if (n < 255) b[n++] = c;
        }
        if (c >= 0) l->p--;
        return (struct obj){ O_NAME, n, { .s = mem_str(l->m, b, n) } };
    }
    if (c == '(') return text_token(l, false);
    if (c == '<' || c == '[') {
        bool dict = false;
        if (c == '<') {
            c = get(l);
            if (c != '<') {
                if (c >= 0) l->p--;
                return text_token(l, true);
            }
            dict = true;
        }
        int from = l->nv;
        while (deep < 60) {
            struct obj o = token(l, deep + 1);
            if (o.t == O_KEY) {
                if (o.n < 0 || !strcmp(l->key, dict ? ">>" : "]")) break;
                if (!strcmp(l->key, "R") && l->nv - from >= 2 && l->v[l->nv - 1].t == O_NUM &&
                    l->v[l->nv - 2].t == O_NUM) {
                    double num = l->v[l->nv - 2].v;
                    l->nv--;
                    l->v[l->nv - 1] =
                        (struct obj){ O_REF, (int)l->v[l->nv].v, { .ref = num > 0 && num < 1e8 ? (int)num : 0 } };
                } else if (!strcmp(l->key, "endobj") || !strcmp(l->key, "stream")) {  // the end is missing
                    l->p -= MIN((i64)strlen(l->key), l->p - (l->all ? l->p - strlen(l->key) : l->buf));
                    break;
                }
                continue;
            }
            push(l, o);
        }
        int n = l->nv - from;
        struct obj r = { dict ? O_DICT : O_ARR, n, { .a = NULL } };
        if (dict) {  // names and values; what does not fit is left out
            r.a = mem_get(l->m, (n + 1) * sizeof(struct obj));
            r.n = 0;
            for (int i = from; i + 1 < l->nv;)
                if (l->v[i].t == O_NAME) r.a[r.n * 2] = l->v[i], r.a[r.n * 2 + 1] = l->v[i + 1], r.n++, i += 2;
                else i++;
        } else {
            r.a = mem_get(l->m, n * sizeof(struct obj));
            if (n) memcpy(r.a, l->v + from, n * sizeof(struct obj));
        }
        l->nv = from;
        return r;
    }
    int n = 0;
    if (c == '>') {
        l->key[n++] = c;
        c = get(l);
        if (c == '>') l->key[n++] = c;
        else if (c >= 0) l->p--;
    } else if (special(c)) l->key[n++] = c;
    else {
        do {
            if (n < (int)sizeof(l->key) - 1) l->key[n++] = c;
            c = get(l);
        } while (c >= 0 && !white(c) && !special(c));
        if (c >= 0) l->p--;
    }
    l->key[n] = 0;
    if (!strcmp(l->key, "true") || !strcmp(l->key, "false")) return (struct obj){ O_BOOL, 0, { .v = *l->key == 't' } };
    if (!strcmp(l->key, "null")) return (struct obj){ O_NULL, 0, { 0 } };
    return (struct obj){ O_KEY, n, { .s = l->key } };
}

struct obj lex_next(struct lex *l) { return token(l, 0); }

// ---- objects --------------------------------------------------------------------------------------------------------
double pd_num(const struct obj *o, double other) { return o->t == O_NUM ? o->v : other; }
int pd_int(const struct obj *o, int other) { return o->t == O_NUM ? (int)CLAMP(o->v, -2e9, 2e9) : other; }
const char *pd_name(const struct obj *o) { return o->t == O_NAME ? o->s : ""; }
bool pd_is(const struct obj *o, const char *name) { return o->t == O_NAME && !strcmp(o->s, name); }
const struct obj *pd_real(struct pdfin *d, const struct obj *o) {
    for (int i = 0; i < 20 && o->t == O_REF; i++) o = pd_load(d, o->ref);
    return o->t == O_REF ? &pd_nil : o;
}

const struct obj *pd_raw(const struct obj *o, const char *key) {
    if (o->t == O_STREAM) o = &o->st->dict;
    if (o->t != O_DICT) return &pd_nil;
    for (int i = o->n - 1; i >= 0; i--)
        if (!strcmp(o->a[i * 2].s, key)) return &o->a[i * 2 + 1];
    return &pd_nil;
}

const struct obj *pd_get(struct pdfin *d, const struct obj *o, const char *key) {
    return pd_real(d, pd_raw(pd_real(d, o), key));
}

const struct obj *pd_at(struct pdfin *d, const struct obj *o, int i) {
    return o->t == O_ARR && i >= 0 && i < o->n ? pd_real(d, &o->a[i]) : &pd_nil;
}

int pd_floats(struct pdfin *d, const struct obj *o, float *v, int n) {
    int k = 0;
    if (o->t == O_ARR)
        for (; k < n && k < o->n; k++) v[k] = pd_num(pd_at(d, o, k), 0);
    return k;
}

char *pd_str(const struct obj *o, char *b, int n) {
    static const u16 DOC[] = { 0x2D8, 0x2C7, 0x2C6, 0x2D9, 0x2DD, 0x2DB, 0x2DA, 0x2DC };  // from 0x18
    static const u16 HIGH[] = { 0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192, 0x2044, 0x2039, 0x203A, 0x2212,
        0x2030, 0x201E, 0x201C, 0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x141, 0x152, 0x160, 0x178,
        0x17D, 0x131, 0x142, 0x153, 0x161, 0x17E, 0, 0x20AC };  // from 0x80
    int k = 0;
    *b = 0;
    if (o->t == O_NAME) return snprintf(b, n, "%s", o->s), b;
    if (o->t != O_STR) return b;
    const u8 *s = (const u8 *)o->s;
    bool be = o->n >= 2 && s[0] == 0xFE && s[1] == 0xFF, le = o->n >= 2 && s[0] == 0xFF && s[1] == 0xFE;
    if (o->n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        k = MIN(o->n - 3, n - 1);
        memcpy(b, s + 3, k);
        return b[k] = 0, b;
    }
    for (int i = be || le ? 2 : 0; i < o->n && k < n - 5;) {
        u32 c = s[i++];
        if (be || le) {
            if (i >= o->n) break;
            c = be ? c << 8 | s[i] : c | s[i] << 8, i++;
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < o->n) {
                u32 e = be ? s[i] << 8 | s[i + 1] : s[i] | s[i + 1] << 8;
                i += 2, c = 0x10000 + ((c & 0x3FF) << 10) + (e & 0x3FF);
            }
            if (c == 0x1B) {  // a mark for the language
                while (i + 1 < o->n && (be ? s[i] << 8 | s[i + 1] : s[i] | s[i + 1] << 8) != 0x1B) i += 2;
                i += 2;
                continue;
            }
        } else if (c >= 0x18 && c < 0x20) c = DOC[c - 0x18];
        else if (c >= 0x80 && c <= 0xA0) c = HIGH[c - 0x80];
        if (c) k += utf8_put(b + k, c);
    }
    return b[k] = 0, b;
}

static struct obj *got_find(struct pdfin *d, int num) {
    if (!d->gcap) return NULL;
    for (u32 h = num * 2654435761u >> 8 & (d->gcap - 1); d->got[h].o; h = (h + 1) & (d->gcap - 1))
        if (d->got[h].num == num) return d->got[h].o;
    return NULL;
}

static void got_put(struct pdfin *d, int num, struct obj *o) {
    if ((d->gn + 1) * 3 > d->gcap * 2) {
        u32 oc = d->gcap, nc = oc ? oc * 2 : 128;
        void *old = d->got, *t = calloc(nc, sizeof(*d->got));
        if (!t) abort();
        d->got = t, d->gcap = nc, d->gn = 0;
        for (u32 i = 0; i < oc; i++) {
            int n = ((typeof(d->got))old)[i].num;
            struct obj *p = ((typeof(d->got))old)[i].o;
            if (p) got_put(d, n, p);
        }
        free(old);
    }
    u32 h = num * 2654435761u >> 8 & (d->gcap - 1);
    while (d->got[h].o) h = (h + 1) & (d->gcap - 1);
    d->got[h].num = num, d->got[h].o = o, d->gn++;
}

void pd_fonts_free(struct pdfin *d);
void pd_cursors_free(struct pdfin *d);

void pd_trim(struct pdfin *d) {
    if (d->work.all < 200000) return;
    mem_free(&d->work);
    free(d->got);
    d->got = NULL, d->gcap = d->gn = 0;
}

void pd_rest(struct pdfin *d) {  // nobody needs it for a while: what can be read again is forgotten
    mem_free(&d->work);
    free(d->got);
    d->got = NULL, d->gcap = d->gn = 0;
    pd_fonts_free(d), pd_cursors_free(d);
}

static i64 find_word(struct pdfin *d, i64 at, const char *w) {  // where it stands, -1
    char b[4096 + 16];
    int n = strlen(w), kept = 0;
    for (;;) {
        ssize_t r = pread(d->fd, b + kept, 4096, at);
        if (r <= 0) return -1;
        char *p = memmem(b, kept + r, w, n);
        if (p) return at - kept + (p - b);
        at += r;
        int k = MIN(n - 1, kept + (int)r);
        memmove(b, b + kept + r - k, k);
        kept = k;
    }
}

static struct obj stream_obj(struct pdfin *d, struct lex *l, struct obj dict, int num, int gen) {
    int c = get(l);
    while (c == ' ') c = get(l);
    if (c == '\r') {
        c = get(l);
        if (c != '\n' && c >= 0) l->p--;
    } else if (c != '\n' && c >= 0) l->p--;
    i64 at = file_pos(l), len = pd_int(pd_get(d, &dict, "Length"), -1);
    bool right = false;
    if (len >= 0 && at + len <= d->size) {
        char b[24] = "";
        int n = pread(d->fd, b, sizeof(b) - 1, at + len), i = 0;
        while (i < n && white(b[i])) i++;
        right = !strncmp(b + i, "endstream", 9) || !strncmp(b + i, "endobj", 6);
    }
    if (!right) {
        i64 e = find_word(d, at, "endstream"), o = e < 0 ? find_word(d, at, "endobj") : -1;
        if (e < 0) e = o < 0 ? d->size : o;
        len = e - at;
        char b[2];
        if (len >= 2 && pread(d->fd, b, 2, e - 2) == 2) len -= b[1] == '\n' ? b[0] == '\r' ? 2 : 1 : b[1] == '\r';
    }
    struct ostream *s = mem_get(l->m, sizeof(*s));
    *s = (struct ostream){ .dict = dict, .at = at, .len = len, .num = num, .gen = gen };
    return (struct obj){ O_STREAM, 0, { .st = s } };
}

static struct obj value_of(struct pdfin *d, struct lex *l, int num, int gen) {  // what stands behind "obj"
    struct obj v = lex_next(l);
    if (v.t == O_KEY) return pd_nil;
    if (v.t == O_NUM) {
        struct obj a = lex_next(l), b = a.t == O_NUM ? lex_next(l) : pd_nil;
        if (b.t == O_KEY && !strcmp(l->key, "R"))
            v = (struct obj){ O_REF, (int)a.v, { .ref = (int)CLAMP(v.v, 0, 1e8) } };
    } else if (v.t == O_DICT) {
        struct obj k = lex_next(l);
        if (k.t == O_KEY && !strcmp(l->key, "stream")) v = stream_obj(d, l, v, num, gen);
    }
    return v;
}

static bool head_of(struct lex *l, int *num, int *gen) {  // "12 0 obj"
    struct obj a = lex_next(l), b = lex_next(l), c = lex_next(l);
    if (a.t != O_NUM || b.t != O_NUM || c.t != O_KEY || strncmp(l->key, "obj", 3)) return false;
    *num = (int)CLAMP(a.v, 0, 1e8), *gen = (int)CLAMP(b.v, 0, 65535);
    return true;
}

static bool xr_room(struct pdfin *d, int n) {
    if (n <= d->nx) return true;
    if (n > 10000000) return false;
    struct xr *x = realloc(d->x, n * sizeof(*x));
    if (!x) return false;
    memset(x + d->nx, 0, (n - d->nx) * sizeof(*x));
    d->x = x, d->nx = n;
    return true;
}

static int box_load(struct pdfin *d, int num) {  // an object stream; its place in d->os or -1
    for (int i = 0; i < (int)LEN(d->os); i++)
        if (d->os[i].num == num && d->os[i].b) return d->os[i].used = ++d->tick, i;
    if (num <= 0 || num >= d->nx || d->x[num].kind != 1) return -1;
    const struct obj *o = pd_load(d, num);
    int n = pd_int(pd_get(d, o, "N"), 0), first = pd_int(pd_get(d, o, "First"), 0);
    size_t len;
    if (o->t != O_STREAM || n < 0 || n > 1000000) return -1;
    u8 *b = pd_bytes(d, o, &len, 64 << 20);
    if (!b) return -1;
    int k = 0;
    for (int i = 1; i < (int)LEN(d->os); i++)
        if (d->os[i].used < d->os[k].used) k = i;
    free(d->os[k].b), free(d->os[k].off);
    d->os[k].num = num, d->os[k].b = b, d->os[k].len = len, d->os[k].first = first, d->os[k].used = ++d->tick;
    d->os[k].off = calloc(n + 1, 2 * sizeof(int));
    struct lex l;
    struct mem m = { 0 };
    lex_mem(&l, d, &m, b, len);
    int i = 0;
    for (; i < n; i++) {
        struct obj a = lex_next(&l), c = lex_next(&l);
        if (a.t != O_NUM || c.t != O_NUM) break;
        d->os[k].off[i * 2] = (int)CLAMP(a.v, 0, 1e8), d->os[k].off[i * 2 + 1] = (int)CLAMP(c.v, 0, 1e8);
    }
    d->os[k].n = i;
    lex_done(&l), mem_free(&m);
    return k;
}

static void mend(struct pdfin *d);

void pf_forget(struct pdfin *d, int num);

static int change_at(const struct pdfin *d, int num) {  // where it is or would be
    int a = 0, z = d->nch;
    while (a < z) {
        int m = (a + z) / 2;
        if (d->ch[m]->num < num) a = m + 1;
        else z = m;
    }
    return a;
}

void change_free(struct change *c) {
    if (!c) return;
    struct mem m = c->m;  // it lies in there itself
    mem_free(&m);
}

struct change *pd_make(struct pdfin *d, int num, const char *text, size_t n, const void *bytes, size_t nb) {
    struct mem m = { 0 };
    struct change *c = mem_get(&m, sizeof(*c));
    struct lex l;
    char *own = mem_get(&m, n + 1);
    memcpy(own, text, n), own[n] = 0;
    lex_mem(&l, d, &m, own, n);
    c->num = num, c->o = lex_next(&l);
    lex_done(&l);
    if (c->o.t == O_KEY) c->o = pd_nil;
    if (bytes && c->o.t == O_DICT) {
        struct ostream *s = mem_get(&m, sizeof(*s));
        u8 *b = mem_get(&m, nb + 1);
        memcpy(b, bytes, nb);
        *s = (struct ostream){ .dict = c->o, .len = nb, .mem = b };
        c->o = (struct obj){ O_STREAM, 0, { .st = s } };
    }
    c->m = m;
    return c;
}

struct change *pd_swap(struct pdfin *d, int num, struct change *c) {
    int i = change_at(d, num);
    struct change *old = i < d->nch && d->ch[i]->num == num ? d->ch[i] : NULL;
    if (c && old) d->ch[i] = c;
    else if (c) {
        if (d->nch == d->cch) {
            d->cch = d->cch * 2 + 16;
            if (!(d->ch = realloc(d->ch, d->cch * sizeof(*d->ch)))) abort();
        }
        memmove(d->ch + i + 1, d->ch + i, (d->nch++ - i) * sizeof(*d->ch));
        d->ch[i] = c;
    } else if (old) memmove(d->ch + i, d->ch + i + 1, (--d->nch - i) * sizeof(*d->ch));
    if (num >= d->top) d->top = num + 1;
    if (old || num < d->nx) pf_forget(d, num), pd_cursors_free(d);
    return old;
}

int pd_fresh(struct pdfin *d) {
    if (d->top < d->nx) d->top = MAX(d->nx, 1);
    return d->top++;
}

const struct obj *pd_load(struct pdfin *d, int num) {
    if (d->nch) {
        int i = change_at(d, num);
        if (i < d->nch && d->ch[i]->num == num) return &d->ch[i]->o;
    }
    if (num <= 0 || num >= d->nx || d->deep > 40) return &pd_nil;
    struct obj *o = got_find(d, num), v = pd_nil;
    if (o) return o;
    struct xr x = d->x[num];
    if (!x.kind) return &pd_nil;
    d->deep++;
    if (x.kind == 1) {
        struct lex l;
        int n = 0, g = 0;
        lex_file(&l, d, &d->work, x.off + d->head);
        bool ok = head_of(&l, &n, &g) && n == num;
        if (!ok && d->head) {
            lex_done(&l), lex_file(&l, d, &d->work, x.off);
            ok = head_of(&l, &n, &g) && n == num;
        }
        if (ok) {
            l.num = num, l.gen = g;
            v = value_of(d, &l, num, g);
        }
        lex_done(&l);
        if (!ok && !d->mended) {  // the table is wrong: look for the objects
            mend(d);
            d->deep--;
            return pd_load(d, num);
        }
    } else {
        int k = box_load(d, x.off), i = x.gen;
        if (k >= 0) {
            if (i >= d->os[k].n || d->os[k].off[i * 2] != num)
                for (i = 0; i < d->os[k].n && d->os[k].off[i * 2] != num; i++);
            i64 at = i < d->os[k].n ? (i64)d->os[k].first + d->os[k].off[i * 2 + 1] : -1;
            if (at >= 0 && at < (i64)d->os[k].len) {
                struct lex l;
                lex_mem(&l, d, &d->work, d->os[k].b + at, d->os[k].len - at);
                v = value_of(d, &l, 0, 0);
                lex_done(&l);
                if (v.t == O_STREAM) v = pd_nil;
            }
        }
    }
    d->deep--;
    if (!(o = got_find(d, num))) {
        o = mem_get(&d->work, sizeof(*o));
        *o = v;
        got_put(d, num, o);
    }
    return o;
}

// ---- opening a stream -----------------------------------------------------------------------------------------------
static struct flow *new_flow(size_t n, struct flow *src, int (*read)(struct flow *, u8 *, int)) {
    struct flow *f = calloc(1, n);
    if (!f) abort();
    f->read = read, f->src = src;
    return f;
}

static struct flow *predict(struct pdfin *d, struct flow *f, const struct obj *p) {
    int kind = pd_int(pd_get(d, p, "Predictor"), 1);
    if (kind < 2) return f;
    struct fpred *q = (void *)new_flow(sizeof(*q), f, pred_read);
    q->kind = kind;
    q->colors = CLAMP(pd_int(pd_get(d, p, "Colors"), 1), 1, 64);
    q->bits = pd_int(pd_get(d, p, "BitsPerComponent"), 8);
    if (q->bits != 1 && q->bits != 2 && q->bits != 4 && q->bits != 16) q->bits = 8;
    int col = CLAMP(pd_int(pd_get(d, p, "Columns"), 1), 1, 1 << 22);
    q->bpp = MAX(1, q->colors * q->bits / 8);
    q->row = (int)(((i64)col * q->colors * q->bits + 7) / 8);
    q->now = calloc(1, q->row + 1), q->was = calloc(1, q->row + 1);
    if (!q->now || !q->was) abort();
    q->f.close = pred_close;
    return &q->f;
}

struct flow *pd_straight(struct pdfin *d, const struct obj *o) {
    if (o->t != O_STREAM) return NULL;
    struct ostream *s = o->st;
    struct flow *f;
    if (s->mem) {
        struct fmem *m = (void *)new_flow(sizeof(*m), NULL, mem_read);
        m->p = s->mem, m->left = s->len;
        f = &m->f;
    } else {
        struct ffile *m = (void *)new_flow(sizeof(*m), NULL, file_read);
        m->fd = d->fd, m->at = s->at, m->left = s->len;
        f = &m->f;
    }
    const struct obj *fl = pd_get(d, o, "Filter"), *dp = pd_get(d, o, "DecodeParms");
    if (fl->t == O_NULL) fl = pd_get(d, o, "F");
    if (dp->t == O_NULL) dp = pd_get(d, o, "DP");
    int n = fl->t == O_ARR ? fl->n : fl->t == O_NAME;
    const struct crypt *c = d->cr;
    bool plain = !c || !s->num || c->stm_none || pd_is(pd_get(d, o, "Type"), "XRef") ||
        (!c->meta && pd_is(pd_get(d, o, "Type"), "Metadata"));
    if (n && pd_is(fl->t == O_ARR ? pd_at(d, fl, 0) : fl, "Crypt")) {
        const struct obj *p = dp->t == O_ARR ? pd_at(d, dp, 0) : dp;
        const char *w = pd_name(pd_get(d, p, "Name"));
        plain |= !*w || !strcmp(w, "Identity");
    }
    if (!plain) {
        u8 key[32];
        int k = pd_objkey(c, s->num, s->gen, c->stm_aes, key);
        if (c->stm_aes) {
            struct faes *a = (void *)new_flow(sizeof(*a), f, aes_read);
            br_aes_ct64_cbcdec_init(&a->k, key, k);
            f = &a->f;
        } else {
            struct frc4 *a = (void *)new_flow(sizeof(*a), f, rc4_read);
            rc4_key(a->s, key, k);
            f = &a->f;
        }
    }
    return f;
}

struct flow *pd_flow(struct pdfin *d, const struct obj *o, const char **codec, const struct obj **parms) {
    if (codec) *codec = NULL;
    if (parms) *parms = &pd_nil;
    struct flow *f = pd_straight(d, o);
    if (!f) return NULL;
    const struct obj *fl = pd_get(d, o, "Filter"), *dp = pd_get(d, o, "DecodeParms");
    if (fl->t == O_NULL) fl = pd_get(d, o, "F");
    if (dp->t == O_NULL) dp = pd_get(d, o, "DP");
    int n = fl->t == O_ARR ? fl->n : fl->t == O_NAME;
    for (int i = 0; i < n && i < 16; i++) {
        const char *w = pd_name(fl->t == O_ARR ? pd_at(d, fl, i) : fl);
        const struct obj *p = dp->t == O_ARR ? pd_at(d, dp, i) : i ? &pd_nil : dp;
        if (!strcmp(w, "FlateDecode") || !strcmp(w, "Fl")) {
            struct fflate *z = (void *)new_flow(sizeof(*z), f, flate_read);
            tinfl_init(&z->z);
            f = predict(d, &z->f, p);
        } else if (!strcmp(w, "LZWDecode") || !strcmp(w, "LZW")) {
            struct flzw *z = (void *)new_flow(sizeof(*z), f, lzw_read);
            z->in.src = f, z->bits = 9, z->next = 258, z->old = -1;
            z->early = pd_int(pd_get(d, p, "EarlyChange"), 1) != 0;
            f = predict(d, &z->f, p);
        } else if (!strcmp(w, "ASCII85Decode") || !strcmp(w, "A85") || !strcmp(w, "ASCIIHexDecode") ||
            !strcmp(w, "AHx") || !strcmp(w, "RunLengthDecode") || !strcmp(w, "RL")) {
            struct ftext *t = (void *)new_flow(sizeof(*t), f, text_read);
            t->in.src = f, t->kind = *w == 'R' ? 'R' : !strcmp(w, "A85") || w[5] == '8' ? '8' : 'H';
            f = &t->f;
        } else if (!strcmp(w, "Crypt")) continue;
        else {
            static const char *const C[] = { "DCTDecode", "DCT", "JPXDecode", "JPX", "CCITTFaxDecode", "CCF",
                "JBIG2Decode", "JB2" };
            int k = 0;
            while (k < (int)LEN(C) && strcmp(C[k], w)) k++;
            if (k == LEN(C) || !codec) {
                flow_close(f);
                return NULL;
            }
            *codec = C[k & ~1];
            if (parms) *parms = p;
            break;
        }
    }
    return f;
}

u8 *pd_bytes(struct pdfin *d, const struct obj *o, size_t *n, size_t most) {
    const char *codec;
    struct flow *f = pd_flow(d, o, &codec, NULL);
    *n = 0;
    if (!f) return NULL;
    size_t cap = 4096, k = 0;
    if (o->st->len > cap) cap = MIN(o->st->len, most) + 1;
    u8 *b = malloc(cap);
    while (b && k < most) {
        if (cap - k < 2) {
            u8 *t = realloc(b, cap = MIN(cap * 2, most + 2));
            if (!t) {
                free(b);
                b = NULL;
                break;
            }
            b = t;
        }
        int r = f->read(f, b + k, (int)MIN(cap - k - 1, 1 << 20));
        if (r <= 0) break;
        k += r;
    }
    flow_close(f);
    if (!b) return NULL;
    u8 *t = realloc(b, k + 1);
    if (t) b = t;
    b[k] = 0;
    *n = k;
    return b;
}

// ---- passwords ------------------------------------------------------------------------------------------------------
static const u8 PAD[32] = { 0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01,
    0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A };

void pd_md5(u8 *out, const void *a, size_t n) {
    br_md5_context c;
    br_md5_init(&c);
    br_md5_update(&c, a, n);
    br_md5_out(&c, out);
}

int pd_objkey(const struct crypt *c, int num, int gen, bool aes, u8 *key) {
    if (c->v >= 5) return memcpy(key, c->key, 32), 32;
    u8 b[32 + 9];
    memcpy(b, c->key, c->n);
    b[c->n] = num, b[c->n + 1] = num >> 8, b[c->n + 2] = num >> 16, b[c->n + 3] = gen, b[c->n + 4] = gen >> 8;
    memcpy(b + c->n + 5, "sAlT", 4);
    pd_md5(key, b, c->n + (aes ? 9 : 5));
    return MIN(c->n + 5, 16);
}

void pd_hash6(const u8 *pw, int n, const u8 *salt, const u8 *u, u8 *out) {
    u8 k[64], *b = malloc(64 * (127 + 64 + 48)), e = 0;
    int kn = 32, un = u ? 48 : 0;
    br_sha256_context s;
    br_sha256_init(&s);
    br_sha256_update(&s, pw, n), br_sha256_update(&s, salt, 8);
    if (u) br_sha256_update(&s, u, 48);
    br_sha256_out(&s, k);
    if (!b) abort();
    for (int i = 0; i < 64 || e > i - 32; i++) {
        int one = n + kn + un;
        memcpy(b, pw, n), memcpy(b + n, k, kn);
        if (u) memcpy(b + n + kn, u, 48);
        for (int j = 1; j < 64; j++) memcpy(b + j * one, b, one);
        br_aes_ct64_cbcenc_keys a;
        u8 iv[16];
        memcpy(iv, k + 16, 16);
        br_aes_ct64_cbcenc_init(&a, k, 16);
        br_aes_ct64_cbcenc_run(&a, iv, b, one * 64);
        int m = 0;
        for (int j = 0; j < 16; j++) m += b[j];
        if (m % 3 == 0) {
            br_sha256_init(&s), br_sha256_update(&s, b, one * 64), br_sha256_out(&s, k), kn = 32;
        } else if (m % 3 == 1) {
            br_sha384_context h;
            br_sha384_init(&h), br_sha384_update(&h, b, one * 64), br_sha384_out(&h, k), kn = 48;
        } else {
            br_sha512_context h;
            br_sha512_init(&h), br_sha512_update(&h, b, one * 64), br_sha512_out(&h, k), kn = 64;
        }
        e = b[one * 64 - 1];
    }
    memcpy(out, k, 32);
    free(b);
}

static void hash5(const struct crypt *c, const u8 *pw, int n, const u8 *salt, const u8 *u, u8 *out) {
    if (c->r >= 6) return pd_hash6(pw, n, salt, u, out);
    br_sha256_context s;
    br_sha256_init(&s);
    br_sha256_update(&s, pw, n), br_sha256_update(&s, salt, 8);
    if (u) br_sha256_update(&s, u, 48);
    br_sha256_out(&s, out);
}

static bool try_user(struct crypt *c, const u8 *pw, int n) {  // up to version 4; pw is n bytes, at most 32
    u8 b[32 + 32 + 4 + 64 + 4], h[16], t[32];
    n = MIN(n, 32);
    memcpy(b, pw, n), memcpy(b + n, PAD, 32 - n);
    memcpy(b + 32, c->o, 32);
    for (int i = 0; i < 4; i++) b[64 + i] = (u32)c->p >> 8 * i;
    memcpy(b + 68, c->id, c->idn);
    int k = 68 + c->idn;
    if (c->r >= 4 && !c->meta) memset(b + k, 255, 4), k += 4;
    pd_md5(h, b, k);
    if (c->r >= 3)
        for (int i = 0; i < 50; i++) pd_md5(h, h, c->n);
    memcpy(c->key, h, c->n);
    if (c->r < 3) {
        pd_rc4(c->key, c->n, PAD, t, 32);
        return !memcmp(t, c->u, 32);
    }
    memcpy(b, PAD, 32), memcpy(b + 32, c->id, c->idn);
    pd_md5(h, b, 32 + c->idn);
    for (int i = 0; i < 20; i++) {
        u8 q[16];
        for (int j = 0; j < c->n; j++) q[j] = c->key[j] ^ i;
        pd_rc4(q, c->n, h, h, 16);
    }
    return !memcmp(h, c->u, 16);
}

static bool try_password(struct crypt *c, const char *text) {
    const u8 *pw = (const u8 *)text;
    int n = strlen(text);
    if (c->v >= 5) {
        n = MIN(n, 127);
        u8 h[32];
        bool owner = false;
        hash5(c, pw, n, c->u + 32, NULL, h);
        if (memcmp(h, c->u, 32)) {
            hash5(c, pw, n, c->o + 32, c->u, h);
            if (memcmp(h, c->o, 32)) return false;
            owner = true;
        }
        hash5(c, pw, n, (owner ? c->o : c->u) + 40, owner ? c->u : NULL, h);
        br_aes_ct64_cbcdec_keys a;
        u8 iv[16] = { 0 };
        br_aes_ct64_cbcdec_init(&a, h, 32);
        memcpy(c->key, owner ? c->oe : c->ue, 32);
        br_aes_ct64_cbcdec_run(&a, iv, c->key, 32);
        c->owner = owner;
        return true;
    }
    if (try_user(c, pw, n)) return true;
    u8 b[32], h[16], u[32];  // the password of the owner gives the one of the user
    n = MIN(n, 32);
    memcpy(b, pw, n), memcpy(b + n, PAD, 32 - n);
    pd_md5(h, b, 32);
    if (c->r >= 3)
        for (int i = 0; i < 50; i++) pd_md5(h, h, 16);
    memcpy(u, c->o, 32);
    for (int i = c->r >= 3 ? 19 : 0; i >= 0; i--) {
        u8 q[16];
        for (int j = 0; j < c->n; j++) q[j] = h[j] ^ i;
        pd_rc4(q, c->n, u, u, 32);
    }
    return c->owner = try_user(c, u, 32);
}

static void take_str(const struct obj *o, u8 *b, int n) {
    if (o->t == O_STR) memcpy(b, o->s, MIN(o->n, n));
}

static bool crypt_open(struct pdfin *d, char *err, int n) {  // false: this kind is not known
    const struct obj *e = pd_get(d, &d->trailer, "Encrypt");
    if (e->t != O_DICT) return true;
    struct crypt *c = mem_get(&d->keep, sizeof(*c));
    memset(c, 0, sizeof(*c));
    c->v = pd_int(pd_get(d, e, "V"), 0), c->r = pd_int(pd_get(d, e, "R"), 2);
    c->n = pd_int(pd_get(d, e, "Length"), 40) / 8;
    c->p = (i32)(i64)pd_num(pd_get(d, e, "P"), 0);
    const struct obj *m = pd_get(d, e, "EncryptMetadata");
    c->meta = !(m->t == O_BOOL && !m->v);
    if (!pd_is(pd_get(d, e, "Filter"), "Standard") || c->v < 1 || c->v > 5 || c->v == 3)
        return snprintf(err, n, "This file is locked in a way that only its own program can open"), false;
    take_str(pd_get(d, e, "O"), c->o, 48), take_str(pd_get(d, e, "U"), c->u, 48);
    take_str(pd_get(d, e, "OE"), c->oe, 32), take_str(pd_get(d, e, "UE"), c->ue, 32);
    const struct obj *id = pd_at(d, pd_get(d, &d->trailer, "ID"), 0);
    if (id->t == O_STR) c->idn = MIN(id->n, 64), memcpy(c->id, id->s, c->idn);
    if (c->v >= 4) {
        const struct obj *cf = pd_get(d, e, "CF");
        for (int i = 0; i < 2; i++) {
            const char *w = pd_name(pd_get(d, e, i ? "StrF" : "StmF"));
            const struct obj *f = pd_get(d, cf, w);
            const char *how = pd_name(pd_get(d, f, "CFM"));
            bool none = !*w || !strcmp(w, "Identity") || !strcmp(how, "None"), aes = !strncmp(how, "AES", 3);
            if (i) c->str_none = none, c->str_aes = aes;
            else c->stm_none = none, c->stm_aes = aes;
        }
        if (c->v == 4) c->n = 16;
    } else if (c->v == 1) c->n = 5;
    c->n = c->v == 5 ? 32 : CLAMP(c->n, 5, 16);
    d->copy_ok = c->p & 16;
    d->locked = !try_password(c, "");
    d->cr = c;
    return true;
}

// ---- where the objects are ------------------------------------------------------------------------------------------
static void set_x(struct pdfin *d, int num, u32 off, int gen, int kind) {
    if (num < 0 || !xr_room(d, num + 1) || d->x[num].kind || d->x[num].gen) return;  // the newest entry counts
    d->x[num] = (struct xr){ off, kind ? gen : 1, kind };
}

static struct obj copy_obj(struct mem *m, struct obj o, int deep) {
    if (o.t == O_STR || o.t == O_NAME) o.s = mem_str(m, o.s, o.n);
    if ((o.t == O_ARR || o.t == O_DICT) && deep < 20) {
        int n = o.t == O_DICT ? o.n * 2 : o.n;
        struct obj *a = mem_get(m, (n + 1) * sizeof(*a));
        for (int i = 0; i < n; i++) a[i] = copy_obj(m, o.a[i], deep + 1);
        o.a = a;
    } else if (o.t == O_ARR || o.t == O_DICT || o.t == O_STREAM) o = pd_nil;
    return o;
}

static void trailer_from(struct pdfin *d, const struct obj *t) {  // the first one counts, but others may complete it
    static const char *const K[] = { "Root", "Encrypt", "ID", "Info", "Size" };
    struct obj a[10];
    int n = 0;
    for (int i = 0; i < 5; i++) {
        const struct obj *o = pd_raw(&d->trailer, K[i]);
        bool new_ = o->t == O_NULL;
        if (new_) o = pd_raw(t, K[i]);
        if (o->t == O_NULL) continue;
        a[n * 2] = (struct obj){ O_NAME, 0, { .s = K[i] } };
        a[n * 2 + 1] = new_ ? copy_obj(&d->keep, *o, 0) : *o;
        n++;
    }
    struct obj *p = mem_get(&d->keep, n * 2 * sizeof(*p));
    memcpy(p, a, n * 2 * sizeof(*p));
    d->trailer = (struct obj){ O_DICT, n, { .a = p } };
}

static bool xref_stream(struct pdfin *d, struct lex *l, i64 *prev) {
    int num, gen;
    if (!head_of(l, &num, &gen)) return false;
    struct obj o = value_of(d, l, 0, 0);
    if (o.t != O_STREAM) return false;
    float w[3] = { 0 };
    if (pd_floats(d, pd_get(d, &o, "W"), w, 3) < 3) return false;
    int a = w[0], b = w[1], c = w[2];
    if (a < 0 || a > 4 || b < 0 || b > 8 || c < 0 || c > 8 || a + b + c < 1) return false;
    int size = pd_int(pd_get(d, &o, "Size"), 0);
    if (size < 0 || size > 10000000) return false;
    const struct obj *ix = pd_get(d, &o, "Index");
    struct flow *f = pd_flow(d, &o, NULL, NULL);
    if (!f) return false;
    int parts = ix->t == O_ARR ? ix->n / 2 : 1;
    for (int i = 0; i < parts; i++) {
        int at = ix->t == O_ARR ? pd_int(pd_at(d, ix, i * 2), 0) : 0,
            n = ix->t == O_ARR ? pd_int(pd_at(d, ix, i * 2 + 1), 0) : size;
        for (int k = 0; k < n && at >= 0; k++) {
            u8 e[20];
            if (flow_all(f, e, a + b + c) < a + b + c) goto end;
            u64 v[3] = { a ? 0 : 1, 0, 0 };
            for (int j = 0; j < a; j++) v[0] = v[0] << 8 | e[j];
            for (int j = 0; j < b; j++) v[1] = v[1] << 8 | e[a + j];
            for (int j = 0; j < c; j++) v[2] = v[2] << 8 | e[a + b + j];
            if (v[1] > 0xFFFFFFFF) continue;
            set_x(d, at + k, v[1], MIN(v[2], 65535), v[0] == 1 ? 1 : v[0] == 2 ? 2 : 0);
        }
    }
end:
    flow_close(f);
    trailer_from(d, &o);
    *prev = pd_int(pd_get(d, &o, "Prev"), 0);
    return true;
}

static bool xref_table(struct pdfin *d, struct lex *l, i64 *prev, i64 *more_) {
    for (;;) {
        struct obj a = lex_next(l);
        if (a.t == O_KEY) {
            if (strcmp(l->key, "trailer")) return false;
            break;
        }
        struct obj b = lex_next(l);
        if (a.t != O_NUM || b.t != O_NUM || a.v < 0 || a.v > 1e7 || b.v < 0 || b.v > 1e7) return false;
        int at = a.v, n = b.v;
        for (int i = 0; i < n; i++) {
            struct obj o = lex_next(l), g = lex_next(l), k = lex_next(l);
            if (o.t != O_NUM || g.t != O_NUM || k.t != O_KEY || (*l->key != 'n' && *l->key != 'f')) return false;
            if (!i && at == 1 && *l->key == 'f' && g.v == 65535 && !o.v) at = 0;  // counted from 1 by mistake
            if (o.v < 4294967296.0) set_x(d, at + i, (u32)o.v, (int)CLAMP(g.v, 0, 65535), *l->key == 'n' && o.v > 0);
            if (!(i & 255)) mem_reset(l->m);
        }
    }
    struct obj t = lex_next(l);
    if (t.t != O_DICT) return false;
    trailer_from(d, &t);
    *prev = (i64)pd_num(pd_raw(&t, "Prev"), 0);
    *more_ = (i64)pd_num(pd_raw(&t, "XRefStm"), 0);
    return true;
}

static bool xref_read(struct pdfin *d) {
    char b[1100];
    i64 from = MAX(0, d->size - 1024), at = -1;
    int n = pread(d->fd, b, 1024, from);
    if (n <= 0) return false;
    b[n] = 0;
    for (int i = n - 9; i >= 0; i--)
        if (!memcmp(b + i, "startxref", 9)) {
            at = strtoll(b + i + 9, NULL, 10);
            break;
        }
    if (at < 0) return false;
    i64 seen[200], todo[2] = { at };
    int ns = 0;
    while (todo[0] || todo[1]) {
        at = todo[1] ? todo[1] : todo[0];
        if (todo[1]) todo[1] = 0;
        else todo[0] = 0;
        bool again = false;
        for (int i = 0; i < ns; i++) again |= seen[i] == at;
        if (again || ns == LEN(seen)) continue;
        seen[ns++] = at;
        struct lex l;
        struct mem m = { 0 };
        bool ok = false;
        i64 prev = 0, extra = 0;
        for (int t = 0; t < (d->head ? 2 : 1) && !ok; t++) {
            lex_file(&l, d, &m, at + (t ? 0 : d->head));
            struct obj k = lex_next(&l);
            if (k.t == O_KEY && !strcmp(l.key, "xref")) ok = xref_table(d, &l, &prev, &extra);
            else if (k.t == O_NUM) {
                lex_done(&l), lex_file(&l, d, &m, at + (t ? 0 : d->head));
                ok = xref_stream(d, &l, &prev);
            }
            lex_done(&l);
        }
        mem_free(&m);
        if (!ok) return false;
        if (extra) todo[1] = extra;
        if (prev > 0) todo[0] = prev;
    }
    return pd_raw(&d->trailer, "Root")->t != O_NULL;
}

static void mend(struct pdfin *d) {  // looks through the whole file for "12 0 obj"
    enum { STEP = 65536, KEEP = 64 };
    d->mended = true;
    char *b = malloc(STEP + KEEP + 1);
    if (!b) return;
    for (int i = 0; i < d->nx; i++)
        if (d->x[i].kind == 1)
            d->x[i] = (struct xr){ 0 };  // those in object streams stay until something better is found
    int kept = 0, now = 0, root = 0, *box = NULL, nbox = 0;
    for (i64 at = 0; !d->stop;) {
        ssize_t r = pread(d->fd, b + kept, STEP, at);
        if (r <= 0) break;
        int n = kept + r;
        b[n] = 0;
        i64 base = at - kept;
        for (char *p = b, *e = b + n - (r < STEP ? 0 : 24); p < e; p++) {
            if (*p == 'o' && p[1] == 'b' && p[2] == 'j' && p > b && (white(p[-1]) || isdigit((u8)p[-1]))) {
                char *q = p;
                while (q > b && white(q[-1])) q--;
                char *g = q;
                while (g > b && isdigit((u8)g[-1])) g--;
                if (g == q || g == b || !white(g[-1])) continue;
                char *m = g;
                while (m > b && white(m[-1])) m--;
                char *s = m;
                while (s > b && isdigit((u8)s[-1])) s--;
                if (s == m || m - s > 8) continue;
                int num = atoi(s), gen = atoi(g);
                if (num < 1 || !xr_room(d, num + 1) || base + (s - b) - d->head < 0) continue;
                d->x[num] = (struct xr){ (u32)(base + (s - b) - d->head), MIN(gen, 65535), 1 };
                now = num;
            } else if (*p == '/' && p[1] == 'O' && !memcmp(p, "/ObjStm", 7)) {
                if (!nbox || box[nbox - 1] != now) {
                    int *t = realloc(box, (nbox + 1) * sizeof(int));
                    if (t) box = t, box[nbox++] = now;
                }
            } else if (*p == '/' && p[1] == 'C' && !memcmp(p, "/Catalog", 8)) root = now;
            else if (*p == '/' && p[1] == 'X' && !memcmp(p, "/XRef", 5) && now) box = box;
            else if (*p == 't' && !memcmp(p, "trailer", 7)) {
                struct lex l;
                lex_file(&l, d, &d->keep, base + (p - b) + 7);
                struct obj t = lex_next(&l);
                if (t.t == O_DICT) {
                    struct obj old = d->trailer;
                    d->trailer = (struct obj){ 0 };  // here the last one counts
                    trailer_from(d, &t);
                    trailer_from(d, &old);
                }
                lex_done(&l);
            }
        }
        at += r;
        int k = MIN(n, KEEP);
        memmove(b, b + n - k, k);
        kept = k;
    }
    free(b);
    mem_free(&d->work), free(d->got);
    d->got = NULL, d->gcap = d->gn = 0;
    if (pd_raw(&d->trailer, "Root")->t != O_REF || pd_get(d, pd_get(d, &d->trailer, "Root"), "Pages")->t != O_DICT) {
        // the trailer may be part of an XRef stream
        for (int i = 1; i < d->nx && pd_raw(&d->trailer, "Root")->t == O_NULL; i++)
            if (d->x[i].kind == 1) {
                const struct obj *o = pd_load(d, i);
                if (o->t == O_STREAM && pd_is(pd_raw(o, "Type"), "XRef")) {
                    struct obj t = o->st->dict;
                    trailer_from(d, &t);
                }
            }
        if (root && pd_get(d, pd_get(d, &d->trailer, "Root"), "Pages")->t != O_DICT) {
            struct obj a[2] = { { O_NAME, 4, { .s = "Root" } }, { O_REF, 0, { .ref = root } } },
                       t = { O_DICT, 1, { .a = a } }, old = d->trailer;
            d->trailer = (struct obj){ 0 };
            trailer_from(d, &t);
            trailer_from(d, &old);
        }
    }
    d->page = realloc(d->page, 1);
    for (int i = 0; i < nbox; i++) {  // what lies in object streams; later ones are newer
        if (d->locked || (d->cr == NULL && pd_raw(&d->trailer, "Encrypt")->t != O_NULL)) break;
        int k = box_load(d, box[i]);
        if (k < 0) continue;
        for (int j = 0; j < d->os[k].n; j++) {
            int num = d->os[k].off[j * 2];
            if (num > 0 && xr_room(d, num + 1) && d->x[num].kind != 1)
                d->x[num] = (struct xr){ box[i], MIN(j, 65535), 2 };
        }
    }
    free(box);
    if (pd_raw(&d->trailer, "Root")->t == O_NULL)
        for (int i = 1; i < d->nx; i++)
            if (d->x[i].kind == 2 && pd_is(pd_get(d, pd_load(d, i), "Type"), "Catalog")) {
                struct obj a[2] = { { O_NAME, 4, { .s = "Root" } }, { O_REF, 0, { .ref = i } } },
                           t = { O_DICT, 1, { .a = a } };
                trailer_from(d, &t);
            }
}

// ---- pages ----------------------------------------------------------------------------------------------------------
static void page_add(struct pdfin *d, int num) {
    if (d->npage % 256 == 0) {
        int *t = realloc(d->page, (d->npage + 256) * sizeof(int));
        if (!t) abort();
        d->page = t;
    }
    d->page[d->npage++] = num;
}

static void walk(struct pdfin *d, int num, int deep, int *left) {
    if (deep > 50 || --*left < 0) return;
    if (d->work.all > 600000) pd_trim(d);
    const struct obj *o = pd_load(d, num), *k = pd_get(d, o, "Kids");
    if (o->t != O_DICT) return;
    if (k->t != O_ARR) return page_add(d, num);
    int n = k->n, *kid = malloc((n + 1) * sizeof(int));
    if (!kid) return;
    for (int i = 0; i < n; i++) kid[i] = k->a[i].t == O_REF ? k->a[i].ref : 0;
    for (int i = 0; i < n; i++)
        if (kid[i] && kid[i] != num) walk(d, kid[i], deep + 1, left);
    free(kid);
}

static void layers(struct pdfin *d) {
    const struct obj *p = pd_get(d, pd_get(d, &d->trailer, "Root"), "OCProperties"), *c = pd_get(d, p, "D");
    if (p->t != O_DICT) return;
    d->layers = true;
    const struct obj *off = pd_get(d, c, "OFF"), *on = pd_get(d, c, "ON"), *all = pd_get(d, p, "OCGs");
    bool base = !pd_is(pd_get(d, c, "BaseState"), "OFF");
    const struct obj *l = base ? off : all;
    if (l->t != O_ARR || !l->n) return;
    d->hidden = malloc(l->n * sizeof(int));
    for (int i = 0; d->hidden && i < l->n; i++) {
        if (l->a[i].t != O_REF) continue;
        bool skip = false;
        if (!base && on->t == O_ARR)
            for (int k = 0; k < on->n; k++) skip |= on->a[k].t == O_REF && on->a[k].ref == l->a[i].ref;
        if (!skip) d->hidden[d->nhidden++] = l->a[i].ref;
    }
}

bool pd_shown(struct pdfin *d, const struct obj *oc) {
    if (!d->layers || oc->t == O_NULL) return true;
    if (oc->t == O_REF)
        for (int i = 0; i < d->nhidden; i++)
            if (d->hidden[i] == oc->ref) return false;
    const struct obj *o = pd_real(d, oc);
    if (!pd_is(pd_get(d, o, "Type"), "OCMD")) return true;
    const struct obj *g = pd_raw(o, "OCGs");
    if (g->t == O_REF && pd_real(d, g)->t == O_ARR) g = pd_real(d, g);
    if (g->t == O_NULL) return true;
    if (g->t != O_ARR) return pd_shown(d, g);
    int on = 0, off = 0;
    for (int i = 0; i < g->n; i++)
        if (g->a[i].t == O_REF) {
            bool h = false;
            for (int k = 0; k < d->nhidden; k++) h |= d->hidden[k] == g->a[i].ref;
            h ? off++ : on++;
        }
    if (!on && !off) return true;
    const char *w = pd_name(pd_get(d, o, "P"));
    return !strcmp(w, "AllOn") ? !off : !strcmp(w, "AnyOff") ? off > 0 : !strcmp(w, "AllOff") ? !on : on > 0;
}

static bool pages(struct pdfin *d) {
    for (int t = 0; t < 2; t++) {
        d->npage = 0;
        const struct obj *r = pd_raw(pd_get(d, &d->trailer, "Root"), "Pages");
        int left = d->nx * 2 + 10;
        if (r->t == O_REF) walk(d, r->ref, 0, &left);
        if (d->npage) break;
        if (!d->mended) mend(d);
        else  // no tree: whatever looks like a page
            for (int i = 1; i < d->nx; i++) {
                if (d->work.all > 600000) pd_trim(d);
                if (d->x[i].kind && pd_is(pd_get(d, pd_load(d, i), "Type"), "Page")) page_add(d, i);
            }
        if (d->npage) break;
    }
    layers(d);
    pd_trim(d);
    return d->npage > 0;
}

struct pdfin *pd_open(const char *path, char *err, int n) {
    struct pdfin *d = calloc(1, sizeof(*d));
    char b[1025];
    struct stat s;
    if (!d) abort();
    *err = 0;
    d->fd = open(path, O_RDONLY | O_CLOEXEC);
    if (d->fd < 0 || fstat(d->fd, &s) || !S_ISREG(s.st_mode)) {
        snprintf(err, n, "%s", d->fd < 0 ? strerror(errno) : "This is no file");
        pd_close(d);
        return NULL;
    }
    d->size = s.st_size, d->copy_ok = true;
    int k = pread(d->fd, b, 1024, 0);
    b[MAX(k, 0)] = 0;
    char *h = k > 0 ? memmem(b, k, "%PDF-", 5) : NULL;
    d->head = h ? h - b : 0;
    bool ok = xref_read(d);
    if (!ok) mend(d);
    if (!h && !d->nx) {
        snprintf(err, n, "This is no PDF file");
        pd_close(d);
        return NULL;
    }
    if (!crypt_open(d, err, n)) {
        pd_close(d);
        return NULL;
    }
    if (d->cr) {  // what was read without the key is wrong
        mem_free(&d->work), free(d->got);
        d->got = NULL, d->gcap = d->gn = 0;
        if (d->mended && !d->locked) mend(d);
    }
    if (d->locked) return d;
    if (!pages(d)) {
        snprintf(err, n, "This PDF file is damaged: it has no pages");
        pd_close(d);
        return NULL;
    }
    return d;
}

bool pd_may(const struct pdfin *d, int what) {
    const struct crypt *c = d->cr;
    if (!c || c->owner) return true;
    if (c->r < 3 && what & (PD_FILL | PD_PAGES)) what = PD_EDIT | PD_NOTES;
    return c->p & what;
}

bool pd_owner(struct pdfin *d, const char *pw) {
    if (!d->cr || d->locked) return !d->cr;
    struct crypt t = *d->cr;
    if (!try_password(&t, pw) || !t.owner) return false;
    d->cr->owner = d->copy_ok = true;
    return true;
}

bool pd_unlock(struct pdfin *d, const char *pw) {
    if (!d->locked) return true;
    if (!try_password(d->cr, pw)) return false;
    d->locked = false, d->copy_ok = pd_may(d, PD_COPY);
    mem_free(&d->work), free(d->got);
    d->got = NULL, d->gcap = d->gn = 0;
    if (d->mended) mend(d);
    pages(d);
    return true;
}

void pd_close(struct pdfin *d) {
    if (!d) return;
    pd_cursors_free(d);
    pd_fonts_free(d);
    if (d->fd >= 0) close(d->fd);
    for (int i = 0; i < (int)LEN(d->os); i++) free(d->os[i].b), free(d->os[i].off);
    mem_free(&d->work), mem_free(&d->keep);
    for (int i = 0; i < d->nch; i++) change_free(d->ch[i]);
    free(d->ch), free(d->got), free(d->x), free(d->page), free(d->hidden);
    free(d);
}

const struct obj *pd_up(struct pdfin *d, const struct obj *o, const char *key) {
    for (int i = 0; i < 50 && o->t == O_DICT; i++, o = pd_get(d, o, "Parent")) {
        const struct obj *v = pd_get(d, o, key);
        if (v->t != O_NULL) return v;
    }
    return &pd_nil;
}

static bool box_of(struct pdfin *d, const struct obj *dict, const char *key, float *b) {
    float v[4];
    if (pd_floats(d, pd_up(d, dict, key), v, 4) < 4) return false;
    b[0] = MIN(v[0], v[2]), b[1] = MIN(v[1], v[3]), b[2] = MAX(v[0], v[2]), b[3] = MAX(v[1], v[3]);
    return b[2] - b[0] > .5f && b[3] - b[1] > .5f && b[2] - b[0] < 1e6f && b[3] - b[1] < 1e6f && fabsf(b[0]) < 1e7f &&
        fabsf(b[1]) < 1e7f;
}

bool pd_page(struct pdfin *d, int i, struct pdpage *p) {
    memset(p, 0, sizeof(*p));
    p->dict = p->res = &pd_nil;
    p->x1 = p->w = 612, p->y1 = p->h = 792;
    if (i < 0 || i >= d->npage) return false;
    p->num = d->page[i];
    p->dict = pd_load(d, p->num);
    p->res = pd_up(d, p->dict, "Resources");
    float m[4], c[4];
    if (!box_of(d, p->dict, "MediaBox", m)) m[0] = m[1] = 0, m[2] = 612, m[3] = 792;
    if (box_of(d, p->dict, "CropBox", c)) {
        float x0 = MAX(m[0], c[0]), y0 = MAX(m[1], c[1]), x1 = MIN(m[2], c[2]), y1 = MIN(m[3], c[3]);
        if (x1 - x0 > .5f && y1 - y0 > .5f) m[0] = x0, m[1] = y0, m[2] = x1, m[3] = y1;
    }
    p->x0 = m[0], p->y0 = m[1], p->x1 = m[2], p->y1 = m[3];
    p->turn = ((int)lround(pd_num(pd_up(d, p->dict, "Rotate"), 0) / 90) * 90 % 360 + 360) % 360;
    float k = clampf(pd_num(pd_get(d, p->dict, "UserUnit"), 1), .01f, 1000);
    p->w = (m[2] - m[0]) * k, p->h = (m[3] - m[1]) * k;
    if (p->turn % 180) {
        float t = p->w;
        p->w = p->h, p->h = t;
    }
    return p->dict->t == O_DICT;
}

int pd_page_new(struct pdfin *d, int num) {
    int i = pd_page_of(d, num);
    if (i >= 0) return i;
    page_add(d, num);
    return d->npage - 1;
}

int pd_page_of(struct pdfin *d, int num) {
    for (int i = 0; i < d->npage; i++)
        if (d->page[i] == num) return i;
    return -1;
}

// ---- writing --------------------------------------------------------------------------------------------------------
void tx_add(struct text *t, const void *s, size_t n) {
    if (t->n + n + 1 > t->c) {
        t->c = MAX(t->c * 2, t->n + n + 200);
        if (!(t->s = realloc(t->s, t->c))) abort();
    }
    memcpy(t->s + t->n, s, n);
    t->s[t->n += n] = 0;
}

void tx_f(struct text *t, const char *fmt, ...) {
    char b[1000];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    tx_add(t, b, CLAMP(n, 0, (int)sizeof(b) - 1));
}

void tx_num(struct text *t, double v) {  // PDF knows no 1e-5
    char b[64];
    int n;
    if (!isfinite(v)) v = 0;
    if (v == (double)(i64)v && fabs(v) < 1e15) n = snprintf(b, sizeof(b), "%lld", (long long)v);
    else {
        int after = fabs(v) >= 1 ? 6 : MIN(12, 6 - (int)floor(log10(fabs(v))));
        n = snprintf(b, sizeof(b), "%.*f", after, MAX(-1e15, MIN(1e15, v)));
        while (n > 1 && b[n - 1] == '0') n--;
        if (b[n - 1] == '.') n--;
        if (!n || (n == 1 && b[0] == '-') || (n == 2 && b[0] == '-' && b[1] == '0')) b[0] = '0', n = 1;
    }
    tx_add(t, b, n);
}

void tx_name(struct text *t, const char *s) {
    tx_add(t, "/", 1);
    for (; *s; s++) {
        u8 c = *s;
        if (c <= 32 || c >= 127 || strchr("()<>[]{}/%#", c)) tx_f(t, "#%02X", c);
        else tx_add(t, s, 1);
    }
}

void tx_str(struct text *t, const void *b, size_t n) {
    const u8 *s = b;
    size_t odd = 0;
    for (size_t i = 0; i < n; i++) odd += s[i] < 32 || s[i] >= 127;
    if (odd * 3 > n) {
        tx_add(t, "<", 1);
        for (size_t i = 0; i < n; i++) tx_f(t, "%02X", s[i]);
        tx_add(t, ">", 1);
        return;
    }
    tx_add(t, "(", 1);
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '(' || s[i] == ')' || s[i] == '\\') tx_add(t, "\\", 1), tx_add(t, s + i, 1);
        else if (s[i] < 32 || s[i] >= 127) tx_f(t, "\\%03o", s[i]);
        else tx_add(t, s + i, 1);
    }
    tx_add(t, ")", 1);
}

void tx_say(struct text *t, const char *utf8) {  // text for people
    bool plain = true;
    for (const u8 *p = (const u8 *)utf8; *p; p++) plain &= *p < 127;
    if (plain) {
        tx_str(t, utf8, strlen(utf8));
        return;
    }
    tx_f(t, "<FEFF");
    for (const char *p = utf8; *p;) {
        u32 c;
        p += utf8_get(p, &c);
        if (c >= 0x10000) tx_f(t, "%04X%04X", 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + (c & 0x3FF));
        else tx_f(t, "%04X", c);
    }
    tx_add(t, ">", 1);
}

void pd_spell(struct text *t, const struct obj *o, const struct spell *how) {
    switch (o->t) {
    case O_BOOL: tx_f(t, o->v ? "true" : "false"); break;
    case O_NUM: tx_num(t, o->v); break;
    case O_NAME: tx_name(t, o->s); break;
    case O_STR:
        if (how && how->str) how->str(how->arg, t, o->s, o->n);
        else tx_str(t, o->s, o->n);
        break;
    case O_REF: {
        int n = how && how->ref ? how->ref(how->arg, o->ref) : o->ref;
        if (n > 0) tx_f(t, "%d 0 R", n);
        else tx_f(t, "null");
        break;
    }
    case O_ARR:
        tx_add(t, "[", 1);
        for (int i = 0; i < o->n; i++) {
            if (i) tx_add(t, " ", 1);
            pd_spell(t, &o->a[i], how);
        }
        tx_add(t, "]", 1);
        break;
    case O_DICT:
        tx_add(t, "<<", 2);
        for (int i = 0; i < o->n; i++) {
            const struct obj *v = &o->a[2 * i + 1];
            if (v->t == O_NULL) continue;
            tx_name(t, o->a[2 * i].s);
            if (v->t != O_NAME && v->t != O_STR && v->t != O_ARR && v->t != O_DICT) tx_add(t, " ", 1);
            pd_spell(t, v, how);
        }
        tx_add(t, ">>", 2);
        break;
    case O_STREAM: pd_spell(t, &o->st->dict, how); break;
    default: tx_f(t, "null");
    }
}

void pd_with(struct text *t, const struct obj *o, int n, const char *const *kv) {
    if (o->t == O_STREAM) o = &o->st->dict;
    tx_add(t, "<<", 2);
    for (int i = 0; o->t == O_DICT && i < o->n; i++) {
        bool other = false;
        for (int k = 0; k < n; k++) other |= !strcmp(kv[2 * k], o->a[2 * i].s);
        if (other || o->a[2 * i + 1].t == O_NULL) continue;
        tx_name(t, o->a[2 * i].s), tx_add(t, " ", 1);
        pd_spell(t, &o->a[2 * i + 1], NULL);
    }
    for (int k = 0; k < n; k++)
        if (kv[2 * k + 1]) tx_name(t, kv[2 * k]), tx_add(t, " ", 1), tx_add(t, kv[2 * k + 1], strlen(kv[2 * k + 1]));
    tx_add(t, ">>", 2);
}
