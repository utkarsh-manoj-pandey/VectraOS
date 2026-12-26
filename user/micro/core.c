// SPDX-License-Identifier: GPL-3.0-or-later
// What the micro languages stand on: memory with a collector, strings, arrays, maps, sorting, numbers as text, input
// and output.
#include "micro.h"
#include <sys/mman.h>

// ---- memory: pages of 64 KB, each for objects of one size; big objects have pages of their own. The collector marks
// and sweeps. It finds
// ---- its roots by looking for addresses on the stack, so C code can hold values without telling anyone.
#define PGSIZE 65536
#define NCLASS 44

struct page {
    char *base;
    u32 size, count;
    bool large;
    size_t bytes;
};

static struct page **pages;
static int npages, cappages;

static struct {
    u64 key;
    struct page *p;
} *ptab;

static u32 ptabmask, ptabn;
static u64 heap_lo = ~0ull, heap_hi;
static struct obj *freelist[NCLASS];
static char *bump[NCLASS], *bump_end[NCLASS], *pool, *pool_end, **spare, *stack_base;
static int nspare, capspare;
static struct obj **marks;
static size_t nmarks, capmarks;

struct block {
    struct block *next;
    size_t n, used;
    u64 data[];
};

static struct block *arena;
bool gc_off = true;
u64 gc_bytes, gc_limit = 32 << 20;

void *mem(size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (!arena || arena->used + n > arena->n) {
        size_t size = MAX(n, (size_t)120 << 10);
        struct block *b = calloc(1, sizeof *b + size);
        if (!b) out_of_memory();
        b->n = size, b->next = arena, arena = b;
    }
    void *p = (char *)arena->data + arena->used;
    arena->used += n;
    return p;
}

static char *map_pages(size_t n) {
    char *p = mmap(NULL, n + PGSIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    char *q = (char *)(((u64)p + PGSIZE - 1) & ~(u64)(PGSIZE - 1));
    if (q > p) munmap(p, q - p);
    if (q + n < p + n + PGSIZE) munmap(q + n, p + PGSIZE - q);
    return q;
}

static void ptab_put(u64 key, struct page *p) {
    if (ptabn * 2 >= ptabmask) {
        u32 cap = ptabmask ? (ptabmask + 1) * 2 : 1024;
        __typeof__(ptab) old = ptab;
        u32 n = ptabmask ? ptabmask + 1 : 0;
        if (!(ptab = calloc(cap, sizeof *ptab))) out_of_memory();
        ptabmask = cap - 1, ptabn = 0;
        for (u32 i = 0; i < n; i++)
            if (old[i].p) ptab_put(old[i].key, old[i].p);
        free(old);
    }
    u32 i = (u32)(key * 0x9E3779B97F4A7C15ull >> 40) & ptabmask;
    while (ptab[i].p) i = (i + 1) & ptabmask;
    ptab[i].key = key, ptab[i].p = p, ptabn++;
}

static struct page *page_at(u64 a) {
    u64 key = a >> 16;
    for (u32 i = (u32)(key * 0x9E3779B97F4A7C15ull >> 40) & ptabmask; ptab[i].p; i = (i + 1) & ptabmask)
        if (ptab[i].key == key) return ptab[i].p;
    return NULL;
}

static struct page *add_page(char *base, size_t bytes, u32 size, bool large) {
    struct page *p = calloc(1, sizeof *p);
    if (npages == cappages) pages = realloc(pages, (cappages = cappages * 2 + 64) * sizeof *pages);
    if (!p || !pages) out_of_memory();
    *p = (struct page){ base, size, large ? 1 : (u32)(bytes / size), large, bytes };
    pages[npages++] = p;
    for (size_t i = 0; i < bytes; i += PGSIZE) ptab_put(((u64)base + i) >> 16, p);
    heap_lo = MIN(heap_lo, (u64)base), heap_hi = MAX(heap_hi, (u64)base + bytes);
    return p;
}

static inline void mark_obj(struct obj *o) {
    if (o->mark) return;
    o->mark = 1;
    if (nmarks == capmarks && !(marks = realloc(marks, (capmarks = capmarks * 2 + 4096) * sizeof *marks)))
        out_of_memory();
    marks[nmarks++] = o;
}

static void mark_word(u64 a) {
    if (a < heap_lo || a >= heap_hi) return;
    struct page *p = page_at(a);
    if (!p) return;
    u32 i = p->large ? 0 : (u32)(a - (u64)p->base) / p->size;
    if (i >= p->count) return;
    struct obj *o = (struct obj *)(p->base + (size_t)i * p->size);
    if (o->kind != K_FREE) mark_obj(o);
}

static inline void mark_val(val v) {
    if (v.t >= T_STR && v.t <= T_ENT) {
        if (v.o) mark_obj(v.o);
    } else if (v.t == T_REF || v.t == T_PTR) {
        if (v.k == AT_SLOT) mark_word((u64)v.p);
        else if (v.o) mark_obj(v.o);
    }
}

__attribute__((no_sanitize("address"))) static void mark_range(const void *from, const void *to) {
    for (const u64 *p = (const u64 *)(((u64)from + 7) & ~7ull); p + 1 <= (const u64 *)to; p++) mark_word(*p);
}

static inline void MARK(void *p) {
    if (p) mark_obj(p);
}

static void mark_all(void) {
    while (nmarks) {
        struct obj *o = marks[--nmarks];
        switch (o->kind) {
        case K_STR: MARK(((struct str *)o)->b); break;
        case K_BUF: {
            struct buf *b = (struct buf *)o;
            if (o->ek == B_VALS)
                for (u32 i = 0; i < b->n; i++) mark_val(((val *)b->data)[i]);
            else if (o->ek == B_PTRS)
                for (u32 i = 0; i < b->n; i++) MARK(((struct obj **)b->data)[i]);
            break;
        }
        case K_ARR: MARK(((struct arr *)o)->b), mark_val(((struct arr *)o)->cmp); break;
        case K_MAP: {
            struct map *m = (struct map *)o;
            MARK(m->b), MARK(m->head), MARK(m->tail), MARK(m->top), mark_val(m->cmp), mark_val(m->dflt);
            break;
        }
        case K_ENT: {
            struct ent *e = (struct ent *)o;
            mark_val(e->k), mark_val(e->v);
            MARK(e->next), MARK(e->prev);
            for (int i = 0; i < o->flag; i++) MARK(e->up[i]);
            break;
        }
        case K_INST: {
            struct inst *in = (struct inst *)o;
            for (int i = 0; i < in->c->nf; i++) mark_val(in->f[i]);
            break;
        }
        case K_FUN: {
            struct fun *f = (struct fun *)o;
            mark_val(f->self);
            for (int i = 0; i < f->ncap; i++) mark_val(f->cap[i]);
            break;
        }
        case K_NAT: {
            struct nat *a = (struct nat *)o;
            mark_val(a->a), mark_val(a->b), mark_val(a->c), mark_word((u64)a->p);
            break;
        }
        case K_IT: {
            struct iter *it = (struct iter *)o;
            mark_val(it->src), mark_val(it->fn), mark_val(it->x), mark_val(it->peek), mark_val(it->all);
            MARK(it->e);
            break;
        }
        }
    }
}

static void sweep(void) {
    bool gone = false;
    int keep = 0;
    gc_bytes = 0;
    memset(freelist, 0, sizeof freelist);
    memset(bump, 0, sizeof bump);
    memset(bump_end, 0, sizeof bump_end);
    for (int i = 0; i < npages; i++) {
        struct page *p = pages[i];
        if (p->large) {
            struct obj *o = (struct obj *)p->base;
            if (o->mark) o->mark = 0, gc_bytes += p->bytes, pages[keep++] = p;
            else munmap(p->base, p->bytes), free(p), gone = true;
            continue;
        }
        u32 live = 0, size = p->size;
        for (u32 j = 0; j < p->count; j++) live += ((struct obj *)(p->base + (size_t)j * size))->mark;
        if (!live) {
            if (nspare == capspare) spare = realloc(spare, (capspare = capspare * 2 + 64) * sizeof *spare);
            spare[nspare++] = p->base;
            free(p), gone = true;
            continue;
        }
        int c = size <= 512 ? (int)size / 16 - 1 : 32;
        static const u16 big[] = { 640, 768, 1024, 1360, 2048, 2720, 4096, 5456, 8192, 10912, 16384, 21840 };
        if (c == 32)
            while (big[c - 32] != size) c++;
        gc_bytes += (u64)live * size;
        struct obj *list = freelist[c];
        for (i64 j = (i64)p->count - 1; j >= 0; j--) {
            struct obj *o = (struct obj *)(p->base + (size_t)j * size);
            if (o->mark) {
                o->mark = 0;
                continue;
            }
            o->kind = K_FREE;
            *(struct obj **)((char *)o + 8) = list;
            list = o;
        }
        freelist[c] = list;
        pages[keep++] = p;
    }
    npages = keep;
    if (gone) {
        memset(ptab, 0, (ptabmask + 1) * sizeof *ptab);
        ptabn = 0, heap_lo = ~0ull, heap_hi = 0;
        for (int i = 0; i < npages; i++) {
            for (size_t j = 0; j < pages[i]->bytes; j += PGSIZE) ptab_put(((u64)pages[i]->base + j) >> 16, pages[i]);
            heap_lo = MIN(heap_lo, (u64)pages[i]->base), heap_hi = MAX(heap_hi, (u64)pages[i]->base + pages[i]->bytes);
        }
    }
}

__attribute__((no_sanitize("address"))) NOINLINE void gc_collect(void) {
    jmp_buf jb;
    __builtin_unwind_init();
    setjmp(jb);
    if (!ptabmask) return;
    mark_range(__builtin_frame_address(0), stack_base);
    mark_range(&jb, &jb + 1);
    mark_range(stack_lo, SP + 64 < stack_hi ? SP + 64 : stack_hi);
    for (struct block *b = arena; b; b = b->next) mark_range(b->data, (char *)b->data + b->used);
    mark_range(cleans, cleans + nclean);
    thr_mark(mark_range);
    mark_all();
    sweep();
    gc_limit = MAX((u64)32 << 20, gc_bytes * 2);
}

void *gc_base(void *set) {
    if (set) stack_base = set;
    return stack_base;
}

static NOINLINE char *new_page(void) {
    char *b;
    if (nspare) memset(b = spare[--nspare], 0, PGSIZE);
    else {
        if (pool == pool_end) {
            if (!(pool = map_pages(PGSIZE * 16))) pool = pool_end = NULL, out_of_memory();
            pool_end = pool + PGSIZE * 16;
        }
        b = pool, pool += PGSIZE;
    }
    return b;
}

void *gc_new(int kind, size_t size) {
    if (UNLIKELY(gc_bytes >= gc_limit) && !gc_off) gc_collect();
    struct obj *o;
    int c;
    if (LIKELY(size <= 512)) c = (int)((size + 15) / 16) - 1, size = (size_t)(c + 1) * 16;
    else {
        static const u16 big[] = { 640, 768, 1024, 1360, 2048, 2720, 4096, 5456, 8192, 10912, 16384, 21840 };
        for (c = 0; c < LEN(big) && size > big[c]; c++) {}
        if (c == LEN(big)) {
            size = (size + PGSIZE - 1) & ~(size_t)(PGSIZE - 1);
            char *b = map_pages(size);
            if (!b) {
                if (!gc_off) gc_collect();
                if (!(b = map_pages(size))) out_of_memory();
            }
            add_page(b, size, 0, true);
            gc_bytes += size;
            o = (struct obj *)b, o->kind = (u8)kind;
            return o;
        }
        size = big[c], c += 32;
    }
    if (LIKELY((o = freelist[c]) != NULL)) {
        freelist[c] = *(struct obj **)((char *)o + 8);
        memset(o, 0, size);
    } else {
        if (UNLIKELY(bump[c] == bump_end[c])) {
            char *b = new_page();
            struct page *p = add_page(b, PGSIZE, (u32)size, false);
            bump[c] = b, bump_end[c] = b + (size_t)p->count * size;
        }
        o = (struct obj *)bump[c], bump[c] += size;
    }
    gc_bytes += size;
    o->kind = (u8)kind;
    return o;
}

// ---- strings ------------------------------------------------------------------------------------
struct str *str_new(const char *s, int n) {
    struct str *o = gc_new(K_STR, sizeof *o + n + 1);
    o->s = o->in, o->len = n, o->cap = n + 1, o->ascii = 2;
    if (n) memcpy(o->in, s, n);
    return o;
}

struct str *str_room(int cap) {
    struct str *o = gc_new(K_STR, sizeof *o + cap + 1);
    o->s = o->in, o->cap = cap + 1, o->ascii = 1;
    return o;
}

static bool plain(const char *s, int n) {
    u64 w;
    for (; n >= 8; s += 8, n -= 8)
        if (memcpy(&w, s, 8), w & 0x8080808080808080ull) return false;
    for (; n; s++, n--)
        if (*s & 0x80) return false;
    return true;
}

static NOINLINE void str_grow(struct str *s, u32 need) {
    // programs print capacity()
    u32 cap = lang == RUST ? MAX(MAX(2 * (s->cap - 1), need - 1), 8) + 1
        : lang == CPP      ? MAX(2 * MAX(s->cap - 1, 15), need - 1) + 1
                           : MAX(s->cap * 2, need + 16);
    struct buf *b = gc_new(K_BUF, sizeof *b + cap);
    memcpy(b->data, s->s, s->len + 1);
    s->b = b, s->s = (char *)b->data, s->cap = cap;
}

void str_add(struct str *s, const char *t, int n) {
    if (n <= 0) return;
    if (s->len + n + 1 > s->cap) str_grow(s, s->len + n + 1);
    if (!s->len && s->ascii == 2) s->ascii = 1;
    if (s->ascii == 1 && !plain(t, n)) s->ascii = 0;
    memmove(s->s + s->len, t, n);
    s->len += n, s->s[s->len] = 0, s->hash = 0;
}

int utf8_put(char *o, u32 c) {
    if (c < 0x80) return o[0] = (char)c, 1;
    if (c < 0x800) return o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
    if (c < 0x10000)
        return o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
    return o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)),
           o[3] = (char)(0x80 | (c & 63)), 4;
}

u32 utf8_get(const char **s, const char *end) {
    const u8 *p = (const u8 *)*s;
    u32 c = *p;
    int n = c < 0x80 ? 0 : c < 0xC2 ? -1 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : c < 0xF5 ? 3 : -1;
    if (n < 0 || (const char *)p + n >= end) return *s += 1, n ? 0xFFFD : c;
    if (n) c &= 0x3F >> n;
    for (int i = 1; i <= n; i++) {
        if ((p[i] & 0xC0) != 0x80) return *s += i, 0xFFFD;
        c = c << 6 | (p[i] & 0x3F);
    }
    return *s += n + 1, c;
}

void str_ch(struct str *s, u32 c) {
    char b[4];
    if (c < 0x80) {
        if (s->len + 2 > s->cap) str_grow(s, s->len + 2);
        if (!s->len) s->ascii = 1;
        s->s[s->len++] = (char)c, s->s[s->len] = 0, s->hash = 0;
        return;
    }
    if (c >= 0xDC00 && c < 0xE000 && s->len >= 3 && (u8)s->s[s->len - 3] == 0xED && (u8)s->s[s->len - 2] >= 0xA0 &&
        (u8)s->s[s->len - 2] < 0xB0) {
        // two halves of a character come together
        u32 hi = 0xD000 | (s->s[s->len - 2] & 63) << 6 | (s->s[s->len - 1] & 63);
        s->len -= 3;
        c = 0x10000 + ((hi - 0xD800) << 10) + (c - 0xDC00);
    }
    str_add(s, b, utf8_put(b, c));
}

void str_fmt(struct str *s, const char *f, ...) {
    char b[600];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    if (n < (int)sizeof b) {
        str_add(s, b, n);
        return;
    }
    char *p = malloc(n + 1);
    va_start(ap, f);
    vsnprintf(p, n + 1, f, ap);
    va_end(ap);
    str_add(s, p, n);
    free(p);
}

bool str_ascii(struct str *s) {
    if (s->ascii == 2) s->ascii = plain(s->s, s->len);
    return s->ascii;
}

int str_units(struct str *s) {
    if (str_ascii(s)) return s->len;
    int n = 0;
    for (u32 i = 0; i < s->len; i++) n += ((s->s[i] & 0xC0) != 0x80) + ((s->s[i] & 0xF8) == 0xF0);
    return n;
}

// where unit i starts; half: it is the second half of a character
static u32 unit_off(struct str *s, int i, bool *half) {
    const char *p = s->s, *e = p + s->len;
    *half = false;
    while (p < e && i > 0) {
        int w = (*p & 0xF8) == 0xF0 ? 2 : 1;
        if (i == 1 && w == 2) {
            *half = true;
            break;
        }
        i -= w;
        for (p++; p < e && (*p & 0xC0) == 0x80; p++) {}
    }
    return (u32)(p - s->s);
}

u32 str_unit(struct str *s, int i) {
    if (str_ascii(s)) return (u8)s->s[i];
    bool half;
    u32 o = unit_off(s, i, &half);
    const char *p = s->s + o;
    if (((u8)p[0] == 0xED) && ((u8)p[1] >= 0xA0)) return 0xD000 | (p[1] & 63) << 6 | (p[2] & 63);
    u32 c = utf8_get(&p, s->s + s->len);
    return c < 0x10000 ? c : half ? 0xDC00 + (c & 0x3FF) : 0xD800 + ((c - 0x10000) >> 10);
}

struct str *str_sub(struct str *s, int from, int to) {
    if (lang != JAVA || str_ascii(s)) return str_new(s->s + from, to - from);
    bool h1, h2;
    u32 a = unit_off(s, from, &h1), b = unit_off(s, to, &h2);
    struct str *r = str_room(b - a + 8);
    if (h1 && a < s->len) {
        str_ch(r, str_unit(s, from));
        for (a++; a < s->len && (s->s[a] & 0xC0) == 0x80; a++) {}
    }
    if (b > a) str_add(r, s->s + a, b - a);
    if (h2) str_ch(r, str_unit(s, to - 1));
    return r;
}

val vstrn(const char *s, int n) { return vS(str_new(s, n)); }
val vstr(const char *s) { return vstrn(s, (int)strlen(s)); }

val vstrf(const char *f, ...) {
    char b[4000];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return vstrn(b, MIN(n, (int)sizeof b - 1));
}

// ---- names --------------------------------------------------------------------------------------
static struct sym **symtab;
static u32 symmask, nsyms;

struct sym *intern(const char *s, int n) {
    u32 h = 5381;
    for (int i = 0; i < n; i++) h = h * 33 ^ (u8)s[i];
    if (nsyms * 2 >= symmask) {
        u32 cap = symmask ? (symmask + 1) * 2 : 4096;
        struct sym **t = calloc(cap, sizeof *t);
        for (u32 i = 0; symmask && i <= symmask; i++)
            for (struct sym *p = symtab[i], *next; p; p = next) {
                u32 g = 5381;
                for (int j = 0; j < p->len; j++) g = g * 33 ^ (u8)p->s[j];
                next = p->next, p->next = t[g & (cap - 1)], t[g & (cap - 1)] = p;
            }
        free(symtab);
        symtab = t, symmask = cap - 1;
    }
    for (struct sym *p = symtab[h & symmask]; p; p = p->next)
        if (p->len == n && !memcmp(p->s, s, n)) return p;
    struct sym *p = calloc(1, sizeof *p + n + 1);
    memcpy(p->s, s, n);
    p->len = n, p->id = (int)++nsyms;
    p->next = symtab[h & symmask], symtab[h & symmask] = p;
    return p;
}

struct sym *internf(const char *f, ...) {
    char b[600];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return intern(b, MIN(n, (int)sizeof b - 1));
}

// ---- arrays: elements of one basic type are packed, everything else is stored as whole values ---
u8 tag_size[T_TAGS] = { [T_BOOL] = 1,
    [T_CHAR] = 2,
    [T_I8] = 1,
    [T_I16] = 2,
    [T_I32] = 4,
    [T_I64] = 8,
    [T_U8] = 1,
    [T_U16] = 2,
    [T_U32] = 4,
    [T_U64] = 8,
    [T_INT] = 8,
    [T_F32] = 4,
    [T_F64] = 8,
    [T_FLT] = 8 };

static struct buf *abuf(int ek, u32 cap) {
    size_t bytes = (size_t)cap * (ek ? tag_size[ek] : sizeof(val));
    struct buf *b = gc_new(K_BUF, sizeof *b + bytes);
    b->n = ek ? 0 : cap, b->h.ek = ek ? B_DATA : B_VALS;
    return b;
}

struct arr *arr_new(int flag, int ek, u32 n) {
    struct arr *a = gc_new(K_ARR, sizeof *a);
    a->h.flag = (u8)flag, a->h.ek = (u8)ek;
    if (n) a->b = abuf(ek, n), a->cap = n, a->n = n;
    return a;
}

val aget(const struct arr *a, u32 i) {
    const void *d = a->b->data;
    size_t j = (size_t)a->off + i;
    switch (a->h.ek) {
    case 0: return ((const val *)d)[j];
    case T_I32: return mk(T_I32, ((const i32 *)d)[j]);
    case T_F64: return vdbl(((const double *)d)[j]);
    case T_FLT: return (val){ .t = T_FLT, .d = ((const double *)d)[j] };
    case T_F32: return (val){ .t = T_F32, .d = ((const float *)d)[j] };
    case T_BOOL: return vbool(((const u8 *)d)[j]);
    case T_U8: return mk(T_U8, ((const u8 *)d)[j]);
    case T_I8: return mk(T_I8, ((const i8 *)d)[j]);
    case T_I16: return mk(T_I16, ((const i16 *)d)[j]);
    case T_U16: return mk(T_U16, ((const u16 *)d)[j]);
    case T_U32: return mk(T_U32, ((const u32 *)d)[j]);
    case T_CHAR:
        return mk(T_CHAR,
            lang == JAVA      ? (i64)((const u16 *)d)[j]
                : lang == CPP ? (i64)((const i8 *)d)[j]
                              : (i64)((const u32 *)d)[j]);
    default: return mk(a->h.ek, ((const i64 *)d)[j]);
    }
}

void arepack(struct arr *a, int ek)  // the type of the elements became known, or they do not fit any more

{
    if (a->h.ek == ek) return;
    struct arr old = *a;
    a->b = a->b && a->cap ? abuf(ek, a->cap) : NULL;
    a->h.ek = (u8)ek;
    for (u32 i = 0; i < a->n; i++) aset(a, i, ek && ek != T_BOOL ? cast_num(aget(&old, i), ek) : aget(&old, i));
}

void aset(struct arr *a, u32 i, val v) {
    int ek = a->h.ek;
    if (ek && v.t != ek) {
        if (v.t == T_REF) v = load(v);
        // a slice: the elements belong to somebody else
        if (lang == RUST && a->h.flag == A_PACK && IS_NUM(v)) v = cast_num(v, ek);
        else if (lang == RUST && ek == T_INT && IS_INT(v) && v.t != T_INT) arepack(a, ek = v.t);
        else if (lang == RUST && ek == T_FLT && IS_FLT(v) && v.t != T_FLT) arepack(a, ek = v.t);
        else if (!IS_NUM(v) && v.t != T_BOOL) arepack(a, ek = 0);
        else if (v.t != ek) v = cast_num(v, ek);
    }
    void *d = a->b->data;
    size_t j = (size_t)a->off + i;
    switch (ek) {
    case 0: ((val *)d)[j] = v; break;
    case T_BOOL: ((u8 *)d)[j] = v.i != 0; break;
    case T_F32: ((float *)d)[j] = (float)v.d; break;
    case T_F64:
    case T_FLT: ((double *)d)[j] = v.d; break;
    case T_CHAR:
        if (lang == JAVA) ((u16 *)d)[j] = (u16)v.i;
        else if (lang == CPP) ((i8 *)d)[j] = (i8)v.i;
        else ((u32 *)d)[j] = (u32)v.i;
        break;
    default:
        switch (tag_size[ek]) {
        case 1: ((u8 *)d)[j] = (u8)v.i; break;
        case 2: ((u16 *)d)[j] = (u16)v.i; break;
        case 4: ((u32 *)d)[j] = (u32)v.i; break;
        default: ((i64 *)d)[j] = v.i;
        }
    }
}

void areserve(struct arr *a, u32 n)  // room for n elements

{
    if (a->b && a->off + n <= a->cap) return;
    size_t w = a->h.ek ? tag_size[a->h.ek] : sizeof(val);
    // a queue that moved on: use the room in front again
    if (a->b && a->off > a->n && n <= a->cap && a->n <= a->cap / 2) {
        memmove(a->b->data, a->b->data + a->off * w, a->n * w);
        a->off = 0;
        return;
    }
    u32 cap = MAX(n, a->n + a->n / 2 + 4);
    if (lang == CPP && a->h.flag == A_LIST) {  // std::vector: what push_back and reserve ask for
        if (a->off && n <= a->cap) {
            memmove(a->b->data, a->b->data + a->off * w, a->n * w);
            a->off = 0;
            return;
        }
        cap = MAX(n, a->b ? 0 : a->cap);
    } else if (!a->b && a->cap) cap = MAX(n, a->cap);  // with_capacity(): the room is only taken now
    else if (lang == RUST && a->h.flag != A_DEQUE) {   // as the real Vec does it: programs print capacity()
        if (a->off && n <= a->cap) {
            memmove(a->b->data, a->b->data + a->off * w, a->n * w);
            a->off = 0;
            return;
        }
        cap = MAX(MAX(n, a->b ? a->cap * 2 : 0), w == 1 ? 8 : 4);
    }
    struct buf *b = abuf(a->h.ek, cap);
    if (a->n) memcpy(b->data, a->b->data + a->off * w, a->n * w);
    a->b = b, a->cap = cap, a->off = 0;
}

void apush(struct arr *a, val v) {
    if (UNLIKELY(!a->b || a->off + a->n >= a->cap))
        areserve(a,
            lang == RUST && a->h.flag != A_DEQUE     ? a->n + 1
                : lang == CPP && a->h.flag == A_LIST ? a->off ? a->n + 1 : MAX(a->n * 2, 1)
                : a->n < 4                           ? 4
                                                     : a->n * 2);
    a->n++, a->mod++;
    aset(a, a->n - 1, v);
}

void afront(struct arr *a, val v) {
    if (!a->off) {
        u32 room = a->n / 2 + 4;
        size_t w = a->h.ek ? tag_size[a->h.ek] : sizeof(val);
        struct buf *b = abuf(a->h.ek, a->n + room * 2);
        if (a->n) memcpy(b->data + room * w, a->b->data, a->n * w);
        a->b = b, a->cap = a->n + room * 2, a->off = room;
    }
    a->off--, a->n++, a->mod++;
    aset(a, 0, v);
}

void ainsert(struct arr *a, u32 i, val v) {
    if (i == 0 && a->n > 16 && !(lang == CPP && a->h.flag == A_LIST)) {
        afront(a, v);
        return;
    }
    apush(a, v);
    if (i + 1 == a->n) return;
    size_t w = a->h.ek ? tag_size[a->h.ek] : sizeof(val);
    char *d = adata(a);
    memmove(d + (i + 1) * w, d + i * w, (a->n - 1 - i) * w);
    aset(a, i, v);
}

void adel(struct arr *a, u32 i, u32 n) {
    if (!n) return;
    a->mod++;
    if (!i) a->off += n, a->n -= n;
    else {
        size_t w = a->h.ek ? tag_size[a->h.ek] : sizeof(val);
        char *d = adata(a);
        memmove(d + i * w, d + (i + n) * w, (a->n - i - n) * w);
        a->n -= n;
    }
    if (!a->n) a->off = 0;
}

struct arr *aslice(struct arr *a, u32 i, u32 n) {
    struct arr *r = gc_new(K_ARR, sizeof *r);
    r->h.flag = a->h.flag, r->h.ek = a->h.ek, r->b = a->b, r->off = a->off + i, r->n = n, r->cap = r->off + n,
    r->ty = a->ty;
    return r;
}

struct arr *acopy(const struct arr *a) {
    struct arr *r = arr_new(a->h.flag, a->h.ek, a->n);
    r->ty = a->ty, r->cmp = a->cmp;
    if (a->n) memcpy(r->b->data, adata(a), (size_t)a->n * (a->h.ek ? tag_size[a->h.ek] : sizeof(val)));
    return r;
}

// ---- maps and sets. Hash tables keep the order that the real libraries have: Java by bucket, C++ (libstdc++) a list
// with new buckets in
// ---- front; "linked" ones keep the order of insertion; trees are skip lists. --------------------
#define MAXLV      12
#define BUCKETS(m) ((struct ent **)(m)->b->data)

struct map *map_new(int kind, bool set) {
    struct map *m = gc_new(K_MAP, sizeof *m);
    m->kind = (u8)kind, m->set = set;
    // C++: this is also where end() points to; every entry knows it, and it knows the map
    if (kind == M_TREE || lang == CPP) {
        int lv = kind == M_TREE ? MAXLV : 0;
        m->top = gc_new(K_ENT, sizeof(struct ent) + (size_t)(lv + 1) * sizeof(struct ent *));
        m->top->h.flag = (u8)(lv + (lang == CPP));
        if (lang == CPP) m->top->up[lv] = (struct ent *)m;
    }
    return m;
}

struct map *owner_of(struct ent *e)  // C++: the map that an entry belongs to

{
    struct obj *o = e->h.flag ? (struct obj *)e->up[e->h.flag - 1] : NULL;
    if (o && o->kind == K_ENT) o = (struct obj *)((struct ent *)o)->up[((struct ent *)o)->h.flag - 1];
    return o && o->kind == K_MAP ? (struct map *)o : NULL;
}

static bool key_eq(struct map *m, val a, val b) {
    if (UNLIKELY(lang == CPP && m->cmp.t != T_NIL)) return before(m->cmp, a, b);  // a function of the program compares
    return eq_val(a, b);
}

static inline u32 bucket(const struct map *m, u64 h) {
    if (lang == CPP) return (u32)(h % m->nb);
    // Hashtable is listed from its end
    if (UNLIKELY(m->order == ORD_HASHTABLE)) return m->nb - 1 - ((u32)h & 0x7fffffff) % m->nb;
    return ((u32)h ^ (u32)h >> 16) & (m->nb - 1);
}

bool map_ahead;

static u64 key_hash(struct map *m, val k) {
    if (lang == CPP) {
        extern u64 cpp_hash(struct map * m, val k);
        return cpp_hash(m, k);
    }
    return hash_val(k);
}

static void link_at(struct map *m, struct ent *e, struct ent *at)  // in front of at; NULL: at the end

{
    e->next = at, e->prev = at ? at->prev : m->tail;
    if (at) at->prev = e;
    else m->tail = e;
    if (e->prev) e->prev->next = e;
    else m->head = e;
}

static void put_bucket(struct map *m, struct ent *e) {
    u32 b = bucket(m, e->hash);
    struct ent **t = BUCKETS(m);
    if (lang == CPP) {
        struct ent *at = t[b];
        // equal keys stay together: a new one comes in front of them, in small tables of strings behind the first
        if (at && m->multi)
            for (struct ent *p = at; p && bucket(m, p->hash) == b; p = p->next)
                if (p->hash == e->hash && key_eq(m, p->k, e->k)) {
                    if (e->k.t == T_STR && m->n <= 20) link_at(m, e, p->next);
                    else {
                        link_at(m, e, p);
                        if (p == at) t[b] = e;
                    }
                    return;
                }
        link_at(m, e, at ? at : m->head);
        t[b] = e;
        return;
    }
    e->up[0] = NULL;
    if (!t[b]) t[b] = e;
    else if (UNLIKELY(m->order == ORD_HASHTABLE || map_ahead)) e->up[0] = t[b], t[b] = e;
    else {
        struct ent *p = t[b];
        while (p->up[0]) p = p->up[0];
        p->up[0] = e;
    }
}

void map_room(struct map *m, u32 nb) {
    struct buf *b = gc_new(K_BUF, sizeof *b + nb * sizeof(struct ent *));
    b->h.ek = B_PTRS, b->n = nb;
    struct buf *old = m->b;
    u32 onb = m->nb;
    if (lang == CPP) {
        struct ent *e = m->head, *last = NULL;
        m->b = b, m->nb = nb, m->head = m->tail = NULL;
        for (struct ent *next; e; last = e, e = next) {
            u32 i = bucket(m, e->hash);
            next = e->next, e->next = e->prev = NULL;
            // equal ones keep their order
            if (m->multi && last && bucket(m, last->hash) == i) link_at(m, e, last->next);
            else {
                struct ent *at = BUCKETS(m)[i];
                link_at(m, e, at ? at : m->head);
                BUCKETS(m)[i] = e;
            }
        }
        return;
    }
    m->b = b, m->nb = nb;
    bool ahead = map_ahead;
    map_ahead = false;
    for (u32 i = 0; i < onb; i++) {
        struct ent *e = ((struct ent **)old->data)[i], *last = e, *next;
        // the tail that stays together keeps its order, the rest is turned round
        if (m->order == ORD_CONCURRENT && e) {
            for (struct ent *p = e->up[0]; p; p = p->up[0])
                if (bucket(m, p->hash) != bucket(m, last->hash)) last = p;
            BUCKETS(m)[bucket(m, last->hash)] = last;
            for (; e != last; e = next) {
                struct ent **t = &BUCKETS(m)[bucket(m, e->hash)];
                next = e->up[0], e->up[0] = *t, *t = e;
            }
        } else
            for (; e; e = next) next = e->up[0], put_bucket(m, e);
    }
    map_ahead = ahead;
}

void map_early(struct map *m) {
    if (m->kind == M_HASH && m->order == ORD_HASHMAP && m->nb && m->n > m->nb * 3 / 4) map_room(m, m->nb * 2);
}

u32 cpp_buckets(u32 n)  // the sizes of libstdc++

{
    static const u8 fast[] = { 1, 2, 2, 3, 5, 5, 7, 7, 11, 11, 11, 11, 13, 13 };
    static const u32 primes[] = { 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83, 89, 97, 103,
        109, 113, 127, 137, 139, 149, 157, 167, 179, 193, 199, 211, 227, 241, 257, 277, 293, 313, 337, 359, 383, 409,
        439, 467, 503, 541, 577, 619, 661, 709, 761, 823, 887, 953, 1031, 1109, 1193, 1289, 1381, 1493, 1613, 1741,
        1879, 2029, 2179, 2357, 2549, 2753, 2971, 3209, 3469, 3739, 4027, 4349, 4703, 5087, 5503, 5953, 6427, 6949,
        7517, 8123, 8783, 9497, 10273, 11113, 12011, 12983, 14033, 15173, 16411, 17749, 19183, 20753, 22447, 24281,
        26267, 28411, 30727, 33223, 35933, 38873, 42043, 45481, 49201, 53201, 57557, 62233, 67307, 72817, 78779, 85229,
        92203, 99733, 107897, 116731, 126271, 136607, 147793, 159871, 172933, 187091, 202409, 218971, 236897, 256279,
        277261, 299951, 324503, 351061, 379787, 410857, 444487, 480881, 520241, 562841, 608903, 658753, 712697, 771049,
        834181, 902483, 976369, 1056323, 1142821, 1236397, 1337629, 1447153, 1565659, 1693859, 1832561, 1982627,
        2144977, 2320627, 2510653, 2716249, 2938679, 3179303, 3439651, 3721303, 4026031, 4355707, 4712381, 5098259,
        5515729, 5967347, 6456007, 6984629, 7556579, 8175383, 8844859, 9569143, 10352717, 11200489, 12117689, 13109983,
        14183539, 15345007, 16601593, 17961079, 19431899, 21023161, 22744717, 24607243, 26622317, 28802401, 31160981,
        33712729, 36473443, 39460231, 42691603, 46187573, 49969847, 54061849, 58488943 };
    if (n < LEN(fast)) return fast[n];
    for (int i = 0; i < LEN(primes); i++)
        if (primes[i] >= n) return primes[i];
    return n | 1;
}

static int key_cmp(struct map *m, val a, val b) {
    if (m->cmp.t == T_NIL) return cmp_val(a, b);
    if (lang == CPP) return before(m->cmp, a, b) ? -1 : before(m->cmp, b, a) ? 1 : 0;
    val v[2] = { a, b };
    return order_of(call_val(m->cmp, v, 2));
}

// last entry before the place of k; after: behind equal ones
static struct ent *tree_find(struct map *m, val k, bool after, struct ent **up) {
    struct ent *p = m->top;
    for (int l = MAXLV - 1; l >= 0; l--) {
        for (struct ent *n; (n = p->up[l]) != NULL; p = n)
            if (after                                  ? key_cmp(m, k, n->k) < 0
                    : m->cmp.t != T_NIL && lang == CPP ? !before(m->cmp, n->k, k)
                    : lang == JAVA                     ? key_cmp(m, k, n->k) <= 0
                                                       : key_cmp(m, n->k, k) >= 0)
                break;
        if (up) up[l] = p;
    }
    return p;
}

struct ent *map_bound(struct map *m, val k, bool after) { return tree_find(m, k, after, NULL)->up[0]; }

struct ent *map_find(struct map *m, val k) {
    if (!m->n) return NULL;
    if (m->kind == M_TREE) {
        struct ent *e = map_bound(m, k, false);
        return e && key_cmp(m, k, e->k) == 0 ? e : NULL;
    }
    u64 h = key_hash(m, k);
    u32 b = bucket(m, h);
    struct ent *e = BUCKETS(m)[b];
    if (lang == CPP) {
        for (; e && bucket(m, e->hash) == b; e = e->next)
            if (e->hash == h && key_eq(m, e->k, k)) return e;
        return NULL;
    }
    for (; e; e = e->up[0])
        if (e->hash == h && eq_val(e->k, k)) return e;
    return NULL;
}

static u32 rnd_level(void) {
    static u32 x = 2463534242u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    int l = 1;
    for (u32 r = x; (r & 3) == 0 && l < MAXLV; r >>= 2) l++;
    return l;
}

struct ent *map_put(struct map *m, val k, val v, bool *isnew) {
    struct ent *e;
    if (isnew) *isnew = false;
    if (m->kind == M_TREE) {
        if (!m->n && lang == JAVA) key_cmp(m, k, k);  // refuses what cannot be compared
        struct ent *up[MAXLV], *p = tree_find(m, k, m->multi, up);
        if (!m->multi && (e = p->up[0]) != NULL && key_cmp(m, k, e->k) == 0) return e;
        int lv = (int)rnd_level();
        e = gc_new(K_ENT, sizeof *e + (size_t)(lv + 1) * sizeof(struct ent *));
        e->h.flag = (u8)(lv + (lang == CPP)), e->k = k, e->v = v;
        if (lang == CPP) e->up[lv] = m->top;
        e->prev = p == m->top ? NULL : p, e->next = p->up[0];
        if (e->next) e->next->prev = e;
        else m->tail = e;
        for (int i = 0; i < lv; i++) e->up[i] = up[i]->up[i], up[i]->up[i] = e;
        if (!e->prev) m->head = e;
        else e->prev->next = e;
        m->n++, m->mod++;
        if (isnew) *isnew = true;
        return e;
    }
    u64 h = key_hash(m, k);
    if (m->n && !m->multi) {
        u32 b = bucket(m, h);
        e = BUCKETS(m)[b];
        if (lang == CPP) {
            for (; e && bucket(m, e->hash) == b; e = e->next)
                if (e->hash == h && key_eq(m, e->k, k)) return e;
        } else
            for (; e; e = e->up[0])
                if (e->hash == h && eq_val(e->k, k)) return e;
    }
    if (lang == CPP) {
        if (!m->nb) map_room(m, m->want ? m->want : 13);
        else if (m->n + 1 > m->nb) map_room(m, cpp_buckets(MAX(m->n + 2, m->nb * 2)));
    } else if (!m->nb) map_room(m, m->want ? m->want : m->order == ORD_HASHTABLE ? 11 : 16);
    else if (m->order == ORD_HASHTABLE && m->n >= m->nb * 3 / 4) map_room(m, m->nb * 2 + 1);
    e = gc_new(K_ENT, sizeof *e + sizeof(struct ent *));
    e->h.flag = 1, e->k = k, e->v = v, e->hash = h;
    put_bucket(m, e);
    if (lang == CPP) e->up[0] = m->top;
    if (m->kind == M_LINKED) {
        if ((e->prev = m->tail) != NULL) m->tail->next = e;
        else m->head = e;
        m->tail = e;
    }
    m->n++, m->mod++;
    if (lang != CPP && m->n + (m->order == ORD_CONCURRENT) > m->nb * 3 / 4 && !map_ahead && m->order != ORD_HASHTABLE)
        map_room(m, m->nb * 2);
    if (isnew) *isnew = true;
    return e;
}

void map_del(struct map *m, struct ent *e) {
    m->n--, m->mod++;
    if (m->kind == M_TREE) {
        struct ent *p = m->top;
        for (int l = MAXLV - 1; l >= 0; l--) {
            for (struct ent *n; (n = p->up[l]) != NULL && n != e; p = n) {
                int c = key_cmp(m, n->k, e->k);
                if (c > 0) break;
                if (c == 0) {  // equal keys: is e behind n?
                    struct ent *q = n;
                    while (q && q != e && key_cmp(m, q->k, e->k) == 0) q = q->next;
                    if (q != e) break;
                }
            }
            if (p->up[l] == e) p->up[l] = e->up[l];
        }
    } else {
        struct ent **t = &BUCKETS(m)[bucket(m, e->hash)];
        if (lang == CPP) {
            if (*t == e) *t = e->next && bucket(m, e->next->hash) == bucket(m, e->hash) ? e->next : NULL;
        } else {
            while (*t != e) t = &(*t)->up[0];
            *t = e->up[0];
            if (m->kind == M_HASH) return;
        }
    }
    if (e->prev) e->prev->next = e->next;
    else m->head = e->next;
    if (e->next) e->next->prev = e->prev;
    else m->tail = e->prev;
}

void map_clear(struct map *m) {
    m->n = 0, m->mod++, m->head = m->tail = NULL;
    if (m->kind == M_TREE) memset(m->top->up, 0, MAXLV * sizeof(struct ent *));
    else if (m->b) memset(m->b->data, 0, m->nb * sizeof(struct ent *));
}

struct ent *map_first(const struct map *m) {
    if (!m->n) return NULL;
    if (m->kind != M_HASH || lang == CPP) return m->head;
    u32 i = 0;
    while (!BUCKETS(m)[i]) i++;
    return BUCKETS(m)[i];
}

struct ent *map_last(const struct map *m) { return m->n ? m->tail : NULL; }

struct ent *map_next(const struct map *m, struct ent *e) {
    if (m->kind != M_HASH || lang == CPP) return e->next;
    if (e->up[0]) return e->up[0];
    for (u32 i = bucket(m, e->hash) + 1; i < m->nb; i++)
        if (BUCKETS(m)[i]) return BUCKETS(m)[i];
    return NULL;
}

struct ent *map_prev(const struct map *m, struct ent *e) { return e ? e->prev : m->tail; }
struct map *map_copy(struct map *m)  // the same order; keys and values are not copied

{
    struct map *r = map_new(m->kind, m->set);
    r->cmp = m->cmp, r->dflt = m->dflt, r->ty = m->ty, r->multi = m->multi, r->order = m->order;
    if (m->kind != M_TREE && m->nb) map_room(r, m->nb);
    if (lang == CPP && m->kind == M_HASH) {
        for (struct ent *e = m->tail; e; e = e->prev) {  // from behind, because new ones go to the front
            struct ent *c = gc_new(K_ENT, sizeof *c + sizeof(struct ent *));
            c->h.flag = 1, c->k = e->k, c->v = e->v, c->hash = e->hash, c->up[0] = r->top;
            if ((c->next = r->head) != NULL) r->head->prev = c;
            else r->tail = c;
            r->head = c, r->n++;
            BUCKETS(r)[bucket(r, c->hash)] = c;
        }
        return r;
    }
    for (struct ent *e = map_first(m); e; e = map_next(m, e)) map_put(r, e->k, e->v, NULL);
    return r;
}

// ---- sorting: merging, so equal elements keep their order ---------------------------------------
int order_of(val v) {
    if (v.t == T_REF) v = load(v);
    // Rust: Ordering::{Less, Equal, Greater}
    if (v.t == T_OBJ && v.in->c->super) return (int)(v.in->c->id - v.in->c->super->id) - 2;
    i64 i = to_i(v);
    return i < 0 ? -1 : i > 0;
}

bool before(val cmp, val a, val b) {
    if (cmp.t == T_NIL) return cmp_val(a, b) < 0;
    if (lang == CPP) {
        extern bool cpp_less(val cmp, val a, val b);
        return cpp_less(cmp, a, b);
    }
    val v[2] = { a, b };
    if (raii && lang == RUST) v[0].x = v[1].x = 1;  // the function only looks at them
    return order_of(call_val(cmp, v, 2)) < 0;
}

static void merge_sort(val *v, val *t, int n, val cmp) {
    if (n <= 8) {
        for (int i = 1; i < n; i++) {
            val x = v[i];
            int j = i;
            while (j > 0 && before(cmp, x, v[j - 1])) v[j] = v[j - 1], j--;
            v[j] = x;
        }
        return;
    }
    int h = n / 2, i = 0, j = h, k = 0;
    merge_sort(v, t, h, cmp), merge_sort(v + h, t, n - h, cmp);
    if (!before(cmp, v[h], v[h - 1])) return;
    memcpy(t, v, h * sizeof *v);
    while (i < h && j < n) v[k++] = before(cmp, v[j], t[i]) ? v[j++] : t[i++];
    while (i < h) v[k++] = t[i++];
}

void sort_vals(val *v, int n, val cmp) {
    if (n < 2) return;
    struct buf *b = abuf(0, n);
    merge_sort(v, (val *)b->data, n, cmp);
}

static int cmp_i64(const void *a, const void *b) {
    return (*(const i64 *)a > *(const i64 *)b) - (*(const i64 *)a < *(const i64 *)b);
}

static int cmp_i32(const void *a, const void *b) {
    return (*(const i32 *)a > *(const i32 *)b) - (*(const i32 *)a < *(const i32 *)b);
}

void sort_arr(struct arr *a, u32 from, u32 to, val cmp) {
    if (to <= from + 1) return;
    if (cmp.t == T_NIL && (a->h.ek == T_I32 || a->h.ek == T_I64 || a->h.ek == T_INT)) {
        int w = tag_size[a->h.ek];
        qsort((char *)adata(a) + (size_t)from * w, to - from, w, w == 4 ? cmp_i32 : cmp_i64);
        return;
    }
    if (cmp.t == T_NIL && lang != JAVA && a->h.ek >= T_CHAR && a->h.ek <= T_U64) {  // other numbers: as 64 bits
        i64 *t = (i64 *)abuf(T_I64, to - from)->data;
        bool uns = a->h.ek == T_U64;
        for (u32 i = from; i < to; i++) t[i - from] = aget(a, i).i ^ (uns ? INT64_MIN : 0);
        qsort(t, to - from, sizeof *t, cmp_i64);
        for (u32 i = from; i < to; i++) aset(a, i, mk(a->h.ek, t[i - from] ^ (uns ? INT64_MIN : 0)));
        return;
    }
    struct buf *b = abuf(0, to - from);
    val *v = (val *)b->data;
    for (u32 i = from; i < to; i++) v[i - from] = aget(a, i);
    sort_vals(v, to - from, cmp);
    for (u32 i = from; i < to; i++) aset(a, i, v[i - from]);
}

// ---- objects of the libraries -------------------------------------------------------------------
struct nat *nat_new(int type) {
    struct nat *n = gc_new(K_NAT, sizeof *n);
    n->type = type;
    return n;
}

struct fun *fun_nat(val (*fn)(struct fun *, val *, int), int m, val self) {
    struct fun *f = gc_new(K_FUN, sizeof *f);
    f->nat = fn, f->m = m, f->self = self;
    return f;
}

// ---- numbers as text ----------------------------------------------------------------------------
int shortest(double d, bool f32, char *dig, int *e10) {
    char b[40];
    int p = f32 ? 6 : 15;
    for (;; p++) {
        snprintf(b, sizeof b, "%.*e", p - 1, d);
        if (p == (f32 ? 9 : 17) || (f32 ? strtof(b, NULL) == (float)d : strtod(b, NULL) == d)) break;
    }
    char *s = b;
    int n = 0;
    if (*s == '-') s++;
    for (; *s && *s != 'e'; s++)
        if (*s != '.') dig[n++] = *s;
    *e10 = atoi(s + 1);
    while (n > 1 && dig[n - 1] == '0') n--;
    dig[n] = 0;
    return n;
}

int fixed_half_up(char *o, double d, bool f32, int prec) {
    char dig[40];
    int e, n = 0, i;
    if (prec > 300) prec = 300;
    if (signbit(d)) o[n++] = '-', d = -d;
    int nd = d == 0 ? 0 : shortest(d, f32, dig, &e), keep = d == 0 ? 0 : e + 1 + prec;  // digits that stay
    if (d == 0) e = 0;
    if (keep < 0) nd = 0;
    else if (nd > keep) {
        bool up = dig[keep] >= '5';
        nd = keep;
        if (up) {
            for (i = nd - 1; i >= 0 && dig[i] == '9'; i--) dig[i] = '0';
            if (i >= 0) dig[i]++;
            else memmove(dig + 1, dig, nd), dig[0] = '1', nd++, e++;
        }
    }
    if (!nd) e = 0;
    if (e < 0 || !nd) o[n++] = '0';
    else
        for (i = 0; i <= e; i++) o[n++] = i < nd ? dig[i] : '0';
    if (prec) o[n++] = '.';
    for (i = 1; i <= prec; i++) {
        int j = e + i;
        o[n++] = nd && j >= 0 && j < nd ? dig[j] : '0';
    }
    o[n] = 0;
    return n;
}

void commas(char *s) {
    if (*s == '-' || *s == '+') s++;
    int n = (int)strspn(s, "0123456789");
    for (int i = n - 3; i > 0; i -= 3) memmove(s + i + 1, s + i, strlen(s + i) + 1), s[i] = ',';
}

void fmt_c(struct str *o, const char *f, val *a, int n) {
    int at = 0;
    for (; *f; f++) {
        if (*f != '%') {
            const char *e = strchrnul(f, '%');
            str_add(o, f, (int)(e - f));
            f = e - 1;
            continue;
        }
        const char *start = f++;
        bool left = false, zero = false, plus = false, space = false, alt = false, comma = false, paren = false;
        int width = 0, prec = -1, idx = -1;
        char *end;
        if (lang == JAVA && *f >= '1' && *f <= '9') {
            long v = strtol(f, &end, 10);
            if (*end == '$') idx = (int)v - 1, f = end + 1;
        }
        for (;; f++) {
            if (*f == '-') left = true;
            else if (*f == '0') zero = true;
            else if (*f == '+') plus = true;
            else if (*f == ' ') space = true;
            else if (*f == '#') alt = true;
            else if (*f == ',' && lang == JAVA) comma = true;
            else if (*f == '(' && lang == JAVA) paren = true;
            else break;
        }
        if (*f == '*' && at < n) {
            width = (int)to_i(a[at++]), f++;
            if (width < 0) left = true, width = -width;
        } else width = (int)strtol(f, &end, 10), f = end;
        if (*f == '.') {
            f++;
            if (*f == '*' && at < n) prec = (int)to_i(a[at++]), f++;
            else prec = (int)strtol(f, &end, 10), f = end;
        }
        if (lang == CPP)
            while (*f && strchr("lhzjtLq", *f)) f++;
        char c = *f, b[700];
        if (!c) {
            if (lang == JAVA) throw_new("java.util.UnknownFormatConversionException", "Conversion = '%c'", f[-1]);
            break;
        }
        if (width > 4000) width = 4000;
        if (c == '%' || (c == 'n' && lang == JAVA)) {
            str_ch(o, c == '%' ? '%' : '\n');
            continue;
        }
        if (!strchr(lang == JAVA ? "dsSfeEgGxXocCbBhH" : "diuscfFeEgGxXop", c)) {
            if (lang == JAVA) throw_new("java.util.UnknownFormatConversionException", "Conversion = '%c'", c);
            str_add(o, start, (int)(f - start) + 1);
            continue;
        }
        int i = idx >= 0 ? idx : at++;
        if (i >= n) {
            if (lang == JAVA)
                throw_new(
                    "java.util.MissingFormatArgumentException", "Format specifier '%.*s'", (int)(f - start) + 1, start);
            continue;
        }
        val v = a[i];
        if (v.t == T_REF) v = load(v);
        struct str *t = str_room(32);
        bool number = false;
#define BAD() throw_new("java.util.IllegalFormatConversionException", "%c != %s", c, java_class_name(v))
        switch (c) {
        case 'd':
        case 'i':
        case 'u':
            if (v.t == T_NIL && lang == JAVA) {
                str_add(t, "null", 4);
                break;
            }
            number = true;
            if (lang == JAVA && v.t == T_NAT && java_is_big(v)) {
                struct str *s = text_of(v);
                char *q = malloc(s->len * 4 / 3 + 3);
                strcpy(q, s->s);
                if (comma) commas(q);
                str_add(t, q, (int)strlen(q));
                free(q);
                break;
            }
            if (lang == JAVA && (!IS_INT(v) || v.t == T_CHAR)) BAD();
            if (c == 'u' || v.t == T_U64)
                sprintf(b, "%llu", (unsigned long long)(tag_size[v.t] <= 4 ? (u32)to_i(v) : (u64)to_i(v)));
            else sprintf(b, "%lld", (long long)to_i(v));
            if (comma) commas(b);
            str_add(t, b, (int)strlen(b));
            break;
        case 'x':
        case 'X':
        case 'o':
        case 'p': {
            if (lang == JAVA && !IS_INT(v)) BAD();
            u64 u = c == 'p'                         ? (u64)v.o
                : tag_size[v.t] == 1                 ? (lang == CPP ? (u32)v.i : (u8)v.i)
                : tag_size[v.t] == 2 && lang == JAVA ? (u16)v.i
                : tag_size[v.t] <= 4                 ? (u32)to_i(v)
                                                     : (u64)to_i(v);
            sprintf(b,
                c == 'X'       ? "%s%llX"
                    : c == 'o' ? "%s%llo"
                               : "%s%llx",
                c == 'p' || (alt && c != 'o') ? c == 'X' ? "0X" : "0x"
                    : alt                     ? "0"
                                              : "",
                (unsigned long long)u);
            if (c == 'p' && !u && lang == CPP) strcpy(b, "(nil)");
            str_add(t, b, (int)strlen(b));
            number = true, plus = space = false;
            break;
        }
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G': {
            if (v.t == T_NIL && lang == JAVA) {
                str_add(t, "null", 4);
                break;
            }
            if (lang == JAVA && c == 'f' && java_is_decimal(v)) {
                struct str *s = call_name(v, "fixed", (val[]){ vint(prec < 0 ? 6 : prec), vbool(comma) }, 2).s;
                str_add(t, s->s, s->len);
                number = true;
                break;
            }
            if (lang == JAVA && !IS_FLT(v)) BAD();
            double d = to_d(v);
            if (prec > 340) prec = 340;
            if (!isfinite(d))
                sprintf(b,
                    lang == JAVA   ? isnan(d) ? "NaN"
                            : d < 0         ? "-Infinity"
                                            : "Infinity"
                        : isnan(d) ? "nan"
                        : d < 0    ? "-inf"
                                   : "inf"),
                    zero = false;
            else if (lang == JAVA && c == 'f') fixed_half_up(b, d, v.t == T_F32, prec < 0 ? 6 : prec);
            else if (lang == JAVA && c == 'g') {
                int p = prec < 0 ? 6 : prec ? prec : 1;
                double m = fabs(d);
                if (m != 0 && (m < 1e-4 || m >= pow(10, p))) snprintf(b, sizeof b, "%.*e", p - 1, d);
                else snprintf(b, sizeof b, "%.*f", m == 0 ? p - 1 : MAX(0, p - 1 - (int)floor(log10(m))), d);
            } else {
                char ff[12] = { '%', alt ? '#' : '.', alt ? '.' : '*', alt ? '*' : c, alt ? c : 0, 0 };
                snprintf(b, sizeof b, ff, prec < 0 ? 6 : prec, d);
            }
            if (comma) commas(b);
            str_add(t, b, (int)strlen(b));
            number = true;
            break;
        }
        case 'c':
        case 'C':
            if (v.t == T_NIL) str_add(t, "null", 4);
            else if (lang == JAVA && !IS_INT(v)) BAD();
            else if (lang == CPP) b[0] = (char)to_i(v), str_add(t, b, 1);
            else str_ch(t, (u32)to_i(v));
            break;
        case 'b':
        case 'B': str_fmt(t, "%s", v.t == T_BOOL ? v.i ? "true" : "false" : v.t == T_NIL ? "false" : "true"); break;
        case 'h':
        case 'H': str_fmt(t, "%x", v.t == T_NIL ? 0 : hash_val(v)); break;
        default: {
            struct str *s = text_of(v);
            int len = s->len;
            if (prec >= 0) {
                if (lang == JAVA) s = str_sub(s, 0, MIN(prec, str_units(s))), len = s->len;
                else len = MIN(len, prec);
            }
            str_add(t, s->s, len);
        }
        }
        if (number) {
            if (t->s[0] != '-' && (plus || space)) {
                struct str *q = str_new(plus ? "+" : " ", 1);
                str_add(q, t->s, t->len), t = q;
            }
            if (paren && t->s[0] == '-') {
                struct str *q = str_new("(", 1);
                str_add(q, t->s + 1, t->len - 1), str_ch(q, ')'), t = q;
            }
            if (prec >= 0 && lang == CPP && strchr("diuxXo", c)) {  // digits, not width
                int neg = t->s[0] == '-' || t->s[0] == '+' || t->s[0] == ' ', nd = t->len - neg;
                if (nd < prec) {
                    struct str *q = str_new(t->s, neg);
                    for (int j = nd; j < prec; j++) str_ch(q, '0');
                    str_add(q, t->s + neg, nd), t = q;
                }
                zero = false;
            }
        }
        if (strchr("SBXHCEG", c) && lang == JAVA)
            for (u32 j = 0; j < t->len; j++)
                if (t->s[j] >= 'a' && t->s[j] <= 'z') t->s[j] -= 32;
        int len = lang == JAVA ? str_units(t) : (int)t->len, pad = width - len;
        if (pad > 0 && !left && !(zero && number))
            while (pad-- > 0) str_ch(o, ' ');
        if (pad > 0 && !left && zero && number) {
            int sign = strchr("-+ (", t->s[0]) && t->len ? 1 : 0;
            if (alt && t->s[sign] == '0' && (t->s[sign + 1] | 32) == 'x') sign += 2;
            str_add(o, t->s, sign);
            while (pad-- > 0) str_ch(o, '0');
            str_add(o, t->s + sign, t->len - sign);
        } else str_add(o, t->s, t->len);
        if (left)
            while (pad-- > 0) str_ch(o, ' ');
    }
}

double to_d(val v) {
    if (IS_FLT(v)) return v.d;
    if (v.t == T_REF) return to_d(load(v));
    return v.t == T_U64 ? (double)v.u : (double)v.i;
}

i64 to_i(val v) {
    if (IS_FLT(v))
        return v.d != v.d                   ? 0
            : v.d >= 9.2233720368547758e18  ? INT64_MAX
            : v.d <= -9.2233720368547758e18 ? INT64_MIN
                                            : (i64)v.d;
    if (v.t == T_REF) return to_i(load(v));
    return v.i;
}

// ---- input and output ---------------------------------------------------------------------------
static char obuf[1 << 15], ibuf[1 << 15];
static int no, ni, iat, tty = -1;
static bool ieof;
jmp_buf *trying;  // C++: something is only tried; what ends the program comes back here
int quiet;        // … and nothing is printed

void out_flush(void) {
    for (int i = 0; i < no;) {
        ssize_t k = write(1, obuf + i, no - i);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        i += (int)k;
    }
    no = 0;
}

void out(const char *s, int n) {
    if (UNLIKELY(quiet)) return;
    if (tty < 0) tty = isatty(1);
    bool line = false;
    while (n > 0) {
        if (no == (int)sizeof obuf) out_flush();
        int k = MIN(n, (int)sizeof obuf - no);
        memcpy(obuf + no, s, k);
        if (tty && !line) line = memchr(s, '\n', k) != NULL;
        no += k, s += k, n -= k;
    }
    if (line) out_flush();
}

void err_out(const char *s, int n) {
    if (UNLIKELY(quiet)) return;
    out_flush();
    while (n > 0) {
        ssize_t k = write(2, s, n);
        if (k <= 0) break;
        s += k, n -= (int)k;
    }
}

int peek_char(void) {
    if (iat < ni) return (u8)ibuf[iat];
    if (ieof) return -1;
    out_flush();
    ssize_t k;
    while ((k = read(0, ibuf, sizeof ibuf)) < 0 && errno == EINTR) {}
    if (k <= 0) return ieof = true, -1;
    ni = (int)k, iat = 0;
    return (u8)ibuf[0];
}

int read_char(void) {
    int c = peek_char();
    if (c >= 0) iat++;
    return c;
}

void unread_char(void)  // the last one comes again

{
    if (iat) iat--;
}

bool read_line(struct str *s) {
    int c = read_char();
    if (c < 0) return false;
    for (; c >= 0 && c != '\n'; c = read_char()) {
        char b = (char)c;
        str_add(s, &b, 1);
    }
    return true;
}

void leave(int code) {
    if (UNLIKELY(trying != NULL)) longjmp(*trying, 1);
    out_flush();
    _exit(code);
}
