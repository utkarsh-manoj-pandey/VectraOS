// SPDX-License-Identifier: GPL-3.0-or-later
// Kernel heap: size-class slabs for small objects, whole buddy blocks for larger ones. Interrupt safe.
#include "sched.h"

struct slab {
    struct slab *next, *prev;
    void *free;
    u16 inuse, total, cls;
    bool listed;
};

static const u16 sizes[] = { 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 2048 };
#define NCLASS ARRAY_LEN(sizes)
static struct slab *partial[NCLASS];
u64 kernel_heap_pages;

static int class_for(size_t n) {
    for (u32 i = 0; i < NCLASS; i++)
        if (n <= sizes[i]) return i;
    return -1;
}

static int slab_order(int cls) { return sizes[cls] >= 1024 ? 2 : sizes[cls] >= 256 ? 1 : 0; }

static void link_slab(struct slab *s) {
    s->prev = NULL;
    s->next = partial[s->cls];
    if (s->next) s->next->prev = s;
    partial[s->cls] = s;
    s->listed = true;
}

static void unlink_slab(struct slab *s) {
    if (s->prev) s->prev->next = s->next;
    else partial[s->cls] = s->next;
    if (s->next) s->next->prev = s->prev;
    s->listed = false;
}

void slab_init(void) {}

// `make KDEBUG=1` fills free objects with a pattern and panics on double frees and on writes to freed memory.
#ifdef DEBUG_SLAB
static void poison(struct slab *s, void *v) { memset((u8 *)v + 8, 0x6b, sizes[s->cls] - 8); }

static void check_poison(struct slab *s, void *v) {
    for (u32 i = 8; i < sizes[s->cls]; i++)
        if (((u8 *)v)[i] != 0x6b)
            panic("kmalloc: %u-byte object %p was changed at offset %u after it was freed (0x%02x)", sizes[s->cls], v,
                i, ((u8 *)v)[i]);
}

static void check_double(struct slab *s, void *v) {
    for (void **o = s->free; o; o = *o)
        if (o == v) panic("kfree: %u-byte object %p freed twice", sizes[s->cls], v);
}
#else
#define poison(s, v)       ((void)0)
#define check_poison(s, v) ((void)0)
#define check_double(s, v) ((void)0)
#endif

static struct slab *new_slab(int cls) {
    int order = slab_order(cls);
    struct page *p = alloc_pages(order, irqs_on() ? 0 : GFP_ATOMIC);
    if (!p) p = alloc_pages(order, GFP_ATOMIC);
    if (!p) return NULL;
    kernel_heap_pages += 1 << order;
    struct slab *s = page_virt(p);
    for (int i = 0; i < (1 << order); i++) {
        p[i].flags = PG_SLAB;
        p[i].mapping = s;
    }
    u32 size = sizes[cls], align = size & -size;  // power-of-two sizes stay naturally aligned
    u32 off = ALIGN_UP((u32)sizeof(struct slab), MIN(align, 1024u));
    s->cls = cls;
    s->inuse = 0;
    s->free = NULL;
    s->total = 0;
    for (; off + size <= (PAGE_SIZE << order); off += size) {
        void **o = (void **)((u8 *)s + off);
        poison(s, o);
        *o = s->free;
        s->free = o;
        s->total++;
    }
    return s;
}

void *kmalloc(size_t n) {
    if (n == 0) n = 1;
    int cls = class_for(n);
    if (cls < 0) {
        int order = 0;
        while ((PAGE_SIZE << order) < n) order++;
        if (order > 10) return NULL;
        struct page *p = alloc_pages(order, irqs_on() ? 0 : GFP_ATOMIC);
        if (!p) return NULL;
        p->flags |= PG_BIG;
        p->index = order;
        kernel_heap_pages += 1UL << order;
        return page_virt(p);
    }
    u64 f = irq_save();
    struct slab *s = partial[cls];
    if (!s) {
        irq_restore(f);
        struct slab *ns = new_slab(cls);
        if (!ns) return NULL;
        f = irq_save();
        link_slab(ns);
        s = ns;
    }
    void **o = s->free;
    s->free = *o;
    check_poison(s, o);
    if (++s->inuse == s->total) unlink_slab(s);
    irq_restore(f);
    return o;
}

void *kzalloc(size_t n) {
    void *p = kmalloc(n);
    if (p) memset(p, 0, n);
    return p;
}

void kfree(void *v) {
    if (!v) return;
    struct page *p = phys_to_page(virt_to_phys(v));
    if (p->flags & PG_BIG) {
        int order = p->index;
        kernel_heap_pages -= 1UL << order;
        p->flags &= ~PG_BIG;
        free_pages(p, order);
        return;
    }
    BUG_ON(!(p->flags & PG_SLAB));
    struct slab *s = p->mapping;
    u64 f = irq_save();
    check_double(s, v);
    poison(s, v);
    *(void **)v = s->free;
    s->free = v;
    if (s->inuse-- == s->total) link_slab(s);
    if (s->inuse == 0 && (s->next || s->prev)) {  // keep one empty slab per class cached
        unlink_slab(s);
        int order = slab_order(s->cls);
        struct page *hp = phys_to_page(virt_to_phys(s));
        for (int i = 0; i < (1 << order); i++) hp[i].flags = 0;
        kernel_heap_pages -= 1 << order;
        free_pages(hp, order);
    }
    irq_restore(f);
}

size_t ksize(const void *v) {
    struct page *p = phys_to_page(virt_to_phys(v));
    return p->flags & PG_BIG ? PAGE_SIZE << p->index : sizes[((struct slab *)p->mapping)->cls];
}

void *krealloc(void *p, size_t n) {
    if (!p) return kmalloc(n);
    size_t old = ksize(p);
    if (n <= old) return p;
    void *q = kmalloc(n);
    if (q) {
        memcpy(q, p, old);
        kfree(p);
    }
    return q;
}

char *kstrdup(const char *s) { return kstrndup(s, strlen(s)); }

char *kstrndup(const char *s, size_t n) {
    char *p = kmalloc(n + 1);
    if (p) {
        memcpy(p, s, n);
        p[n] = 0;
    }
    return p;
}

void *dma_alloc(size_t n, u64 *phys) {
    int order = 0;
    while ((PAGE_SIZE << order) < n) order++;
    struct page *p = alloc_pages(order, GFP_ZERO | GFP_DMA32);
    if (!p) return NULL;
    kernel_heap_pages += 1UL << order;
    if (phys) *phys = page_to_phys(p);
    return page_virt(p);
}

void dma_free(void *v, size_t n) {
    int order = 0;
    while ((PAGE_SIZE << order) < n) order++;
    kernel_heap_pages -= 1UL << order;
    free_pages(phys_to_page(virt_to_phys(v)), order);
}
