// SPDX-License-Identifier: GPL-3.0-or-later
// Physical page allocator: a buddy system with a separate zone below 4 GiB for 32-bit DMA devices.
#include "fs.h"
#include "../../third_party/limine-protocol/limine.h"

#define MAX_ORDER 11

struct zone {
    struct list free[MAX_ORDER];
    u64 nfree;
};

static struct zone zones[2];  // 0: below 4 GiB, 1: the rest
struct page *page_array;
// ram_pages: installed memory, with the kernel and the system image; total_pages: what the allocator manages
u64 max_pfn, ram_pages, total_pages, free_page_count, cached_page_count, anon_page_count, dirty_page_count;
extern volatile struct limine_memmap_request memmap_request;

// `make KDEBUG=1` fills free pages with a pattern and panics when somebody has written to one of them.
#ifdef DEBUG_SLAB
#define POISON 0x6b6b6b6b6b6b6b6bUL
static void poison(struct page *p, int n) { memset(page_virt(p), POISON & 0xff, (u64)n * PAGE_SIZE); }

static void check_poison(struct page *p, int n) {
    u64 *w = page_virt(p);
    for (int i = 0; i < n * 512; i++)
        if (w[i] != POISON)
            panic("page %lx was changed at offset %d after it was freed (%016lx %016lx)", page_to_phys(p), i * 8, w[i],
                w[i ^ 1]);
}
#else
#define poison(p, n)       ((void)0)
#define check_poison(p, n) ((void)0)
#endif

static inline struct zone *zone_of(u64 pfn) { return &zones[pfn >= (4 * GB >> PAGE_SHIFT)]; }

static void buddy_free(u64 pfn, int order) {
    struct zone *z = zone_of(pfn);
    z->nfree += 1UL << order;
    free_page_count += 1UL << order;
    while (order < MAX_ORDER - 1) {
        u64 b = pfn ^ (1UL << order);
        if (b >= max_pfn) break;
        struct page *bp = &page_array[b];
        if (!(bp->flags & PG_FREE) || bp->index != (u64)order || zone_of(b) != z) break;
        list_del(&bp->lru);
        bp->flags = 0;
        pfn &= ~(1UL << order);
        order++;
    }
    struct page *p = &page_array[pfn];
    p->flags = PG_FREE;
    p->index = order;
    p->refs = 0;
    list_add(&z->free[order], &p->lru);
}

static void add_range(u64 start, u64 end) {  // page-aligned physical range becomes allocatable
    u64 pfn = start >> PAGE_SHIFT, e = end >> PAGE_SHIFT;
    total_pages += e - pfn;
    while (pfn < e) {
        int o = MAX_ORDER - 1;
        while (o && ((pfn & ((1UL << o) - 1)) || pfn + (1UL << o) > e)) o--;
        for (u64 i = 0; i < (1UL << o); i++) page_array[pfn + i].flags = 0;
        poison(&page_array[pfn], 1 << o);
        buddy_free(pfn, o);
        pfn += 1UL << o;
    }
}

void pmm_init(void) {
    struct limine_memmap_response *mm = memmap_request.response;
    for (int z = 0; z < 2; z++)
        for (int o = 0; o < MAX_ORDER; o++) list_init(&zones[z].free[o]);
    struct limine_memmap_entry *best = NULL;
    for (u64 i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE || e->type == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE ||
            e->type == LIMINE_MEMMAP_EXECUTABLE_AND_MODULES)
            ram_pages += e->length >> PAGE_SHIFT, max_pfn = MAX(max_pfn, (e->base + e->length) >> PAGE_SHIFT);
    }
    u64 need = ALIGN_UP(max_pfn * sizeof(struct page), PAGE_SIZE);
    for (u64 i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->length >= need && (!best || e->length > best->length)) best = e;
    }
    if (!best) panic("no memory region can hold the page array (%lu KiB)", need / 1024);
    page_array = phys_to_virt(best->base);
    memset(page_array, 0, need);
    for (u64 i = 0; i < max_pfn; i++) {
        page_array[i].flags = PG_RESERVED;
        page_array[i].refs = 1;
    }
    for (u64 i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        u64 s = ALIGN_UP(e->base, PAGE_SIZE), t = ALIGN_DOWN(e->base + e->length, PAGE_SIZE);
        if (e == best) s = ALIGN_UP(best->base + need, PAGE_SIZE);
        if (s < PAGE_SIZE) s = PAGE_SIZE;  // physical page 0 stays unused so 0 can mean "none"
        if (s < t) add_range(s, t);
    }
}

// Bootloader structures and stacks live in reclaimable memory. The list is copied first because freeing the first
// region may already overwrite the map itself.
static struct {
    u64 s, e;
} boot_ranges[128];

static int nboot_ranges;

void pmm_reclaim_boot_memory_prepare(void) {
    struct limine_memmap_response *mm = memmap_request.response;
    for (u64 i = 0; i < mm->entry_count && nboot_ranges < 128; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE) continue;
        u64 s = MAX(ALIGN_UP(e->base, PAGE_SIZE), PAGE_SIZE), t = ALIGN_DOWN(e->base + e->length, PAGE_SIZE);
        if (s < t) {
            boot_ranges[nboot_ranges].s = s;
            boot_ranges[nboot_ranges++].e = t;
        }
    }
}

void pmm_reclaim_boot_memory(void) {
    u64 before = total_pages;
    for (int i = 0; i < nboot_ranges; i++) add_range(boot_ranges[i].s, boot_ranges[i].e);
    kprintf("mm: reclaimed %lu KiB of bootloader memory\n", (total_pages - before) * 4);
}

static struct page *zone_alloc(struct zone *z, int order) {
    for (int o = order; o < MAX_ORDER; o++) {
        if (list_empty(&z->free[o])) continue;
        struct page *p = list_first(&z->free[o], struct page, lru);
        list_del(&p->lru);
        p->flags = 0;
        while (o > order) {
            o--;
            struct page *b = p + (1UL << o);
            b->flags = PG_FREE;
            b->index = o;
            b->refs = 0;
            list_add(&z->free[o], &b->lru);
        }
        z->nfree -= 1UL << order;
        free_page_count -= 1UL << order;
        return p;
    }
    return NULL;
}

bool memory_low(void) { return free_page_count < total_pages / 32 + 256; }

struct page *alloc_pages(int order, int gfp) {
    static bool reclaiming;
    static u64 pause;
    if (!(gfp & GFP_ATOMIC) && !reclaiming && free_page_count < total_pages / 64 + 128 + (1UL << order)) {
        long want = total_pages / 64 + 64;
        reclaiming = true;  // reclaim itself allocates (compression buffers)
        // When there was hardly anything to be had, the next pages come from the reserve before it is tried again.
        if (pause) pause--;
        else if (reclaim_pages(want) < want / 8) pause = want / 8;
        reclaiming = false;
    }
    for (int tries = 0;; tries++) {
        u64 f = irq_save();
        struct page *p = NULL;
        // User memory leaves a small reserve so the kernel can always make progress.
        if (!(gfp & GFP_USER) || free_page_count > 96) {
            if (!(gfp & GFP_DMA32)) p = zone_alloc(&zones[1], order);
            if (!p) p = zone_alloc(&zones[0], order);
        }
        if (p) {
            for (int i = 0; i < (1 << order); i++) {
                p[i].refs = 1;
                p[i].flags = 0;
                p[i].mapping = NULL;
                list_init(&p[i].lru);
            }
            irq_restore(f);
            check_poison(p, 1 << order);
            if (gfp & GFP_ZERO) memset(page_virt(p), 0, PAGE_SIZE << order);
            return p;
        }
        irq_restore(f);
        if ((gfp & GFP_ATOMIC) || reclaiming || tries >= 3) return NULL;
        reclaiming = true;
        long got = reclaim_pages(256 << tries);
        reclaiming = false;
        if (!got && tries) return NULL;
    }
}

void free_pages(struct page *p, int order) {
    BUG_ON(p->flags & (PG_FREE | PG_RESERVED));
    u64 f = irq_save();
    for (int i = 0; i < (1 << order); i++) {
        p[i].flags = 0;
        p[i].refs = 0;
        p[i].mapping = NULL;
    }
    poison(p, 1 << order);
    buddy_free(p - page_array, order);
    irq_restore(f);
}

void page_put(struct page *p) {
    BUG_ON(p->refs <= 0);
    if (--p->refs == 0) {
        if (p->flags & PG_ANON) anon_page_count--;
        if (!(p->flags & PG_RESERVED)) free_pages(p, 0);
    }
}

long reclaim_pages(long want) {
    long got = pagecache_reclaim(want);
    if (got < want) {
        got += mm_compress_some(want - got);
        got += pagecache_reclaim(want > got ? want - got : 0);
    }
    return got;
}
