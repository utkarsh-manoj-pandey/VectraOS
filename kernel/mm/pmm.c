// SPDX-License-Identifier: GPL-3.0-or-later
// Physical page allocator: a buddy system with a separate zone below 4 GiB for 32-bit DMA devices.
#include "fs.h"
#include "../../third_party/limine-protocol/limine.h"

#define MAX_ORDER 11
#define BLOCK     (1UL << (MAX_ORDER - 1))  // pages in the largest block: buddies never look any further
#define CHUNK     (16 * BLOCK)              // 64 MiB

struct zone {
    struct list free[MAX_ORDER];
    u64 nfree;
};

// The page array has a fixed address, but only the parts that describe memory in use are backed. Memory nobody has
// asked for yet waits in `spare` and takes no descriptors: those of 24 GiB alone would fill 256 MiB. It counts as free.
struct range {
    u64 s, e;  // page numbers
};

static struct range spare[256], ram[128];
static int nspare, nram;
static struct zone zones[2];  // 0: below 4 GiB, 1: the rest
static u64 spare_pages[2];    // the same split
_Static_assert(BLOCK * sizeof(struct page) % PAGE_SIZE == 0, "blocks must not share pages of the page array");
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

static inline int zone_nr(u64 pfn) { return pfn >= (4 * GB >> PAGE_SHIFT); }

static void buddy_free(u64 pfn, int order) {
    struct zone *z = &zones[zone_nr(pfn)];
    z->nfree += 1UL << order;
    free_page_count += 1UL << order;
    while (order < MAX_ORDER - 1) {
        struct page *bp = &page_array[pfn ^ (1UL << order)];
        if (!(bp->flags & PG_FREE) || bp->index != (u64)order) break;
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

static void add_range(u64 pfn, u64 e) {  // these pages become allocatable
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

static void add_spare(u64 start, u64 end) {                                             // physical addresses
    u64 s = MAX(ALIGN_UP(start, PAGE_SIZE) >> PAGE_SHIFT, 1UL), e = end >> PAGE_SHIFT;  // 0 can mean "no page"
    u64 mid = 4 * GB >> PAGE_SHIFT;
    if (s < mid && e > mid) {
        add_spare(mid << PAGE_SHIFT, end);
        e = mid;
    }
    if (s >= e || nspare == (int)ARRAY_LEN(spare)) return;
    spare[nspare++] = (struct range){ s, e };
    spare_pages[zone_nr(s)] += e - s;
    total_pages += e - s;
    free_page_count += e - s;
}

// Backs the descriptors of one block, all of them reserved at first. The pages for that come from *at on.
static bool back_block(u64 pfn, u64 *at, u64 end) {
    for (u64 va = (u64)&page_array[pfn]; va < (u64)&page_array[pfn + BLOCK]; va += PAGE_SIZE) {
        u64 *t = phys_to_virt(kernel_pml4_phys ? kernel_pml4_phys : READ_CR(3) & PTE_ADDR);
        for (int sh = 39; sh >= 12; sh -= 9) {
            u64 *e = &t[(va >> sh) & 511];
            if (!(*e & PTE_P)) {
                if (*at >= end) return false;
                u64 pa = (*at)++ << PAGE_SHIFT;
                memset(phys_to_virt(pa), 0, PAGE_SIZE);
                *e = pa | PTE_P | PTE_W | (sh == 12 ? PTE_G | (cpu_feat.nx ? PTE_NX : 0) : 0);
            } else if (sh == 12) {
                return true;  // shares its block with memory that is in use already
            }
            t = phys_to_virt(*e & PTE_ADDR);
        }
    }
    for (u64 i = pfn; i < pfn + BLOCK; i++) {
        page_array[i].flags = PG_RESERVED;
        page_array[i].refs = 1;
    }
    return true;
}

// Hands the next piece of spare memory to the buddy system. Its first pages hold its own descriptors.
static bool use_spare(int zone) {
    if (!spare_pages[zone]) return false;
    struct range *r = NULL;
    for (int i = 0; i < nspare; i++)
        if (zone_nr(spare[i].s) == zone && (!r || spare[i].e - spare[i].s > r->e - r->s)) r = &spare[i];
    u64 s = r->s, first = ALIGN_DOWN(s, BLOCK), e = MIN(r->e, first + CHUNK), at = s;
    r->s = e;
    if (e == r->e) *r = spare[--nspare];
    spare_pages[zone] -= e - s;
    total_pages -= e - s;
    free_page_count -= e - s;
    for (u64 b = first; b < e; b += BLOCK)
        if (!back_block(b, &at, e)) return true;  // too small to hold them: such a crumb is given up
    add_range(at, e);
    return true;
}

void pmm_init(void) {
    struct limine_memmap_response *mm = memmap_request.response;
    for (int z = 0; z < 2; z++)
        for (int o = 0; o < MAX_ORDER; o++) list_init(&zones[z].free[o]);
    for (u64 i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE || e->type == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE ||
            e->type == LIMINE_MEMMAP_EXECUTABLE_AND_MODULES) {
            u64 a = e->base >> PAGE_SHIFT, b = (e->base + e->length) >> PAGE_SHIFT;
            ram_pages += b - a;
            max_pfn = MAX(max_pfn, b);
            if (nram && (ram[nram - 1].e == a || nram == (int)ARRAY_LEN(ram))) ram[nram - 1].e = b;
            else ram[nram++] = (struct range){ a, b };
        }
        if (e->type == LIMINE_MEMMAP_USABLE) add_spare(e->base, e->base + e->length);
    }
    use_spare(0);
    use_spare(1);
    if (!free_page_count) panic("no usable memory");
}

bool phys_is_ram(u64 phys) {  // used by the kernel and by programs, and not by the firmware
    for (int i = 0; i < nram; i++)
        if (phys >> PAGE_SHIFT >= ram[i].s && phys >> PAGE_SHIFT < ram[i].e) return true;
    return false;
}

// Bootloader structures and stacks live in reclaimable memory. The list is copied first because using the first
// region may already overwrite the map itself.
static struct range boot_ranges[128];
static int nboot_ranges;

void pmm_reclaim_boot_memory_prepare(void) {
    struct limine_memmap_response *mm = memmap_request.response;
    for (u64 i = 0; i < mm->entry_count && nboot_ranges < 128; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE)
            boot_ranges[nboot_ranges++] = (struct range){ e->base, e->base + e->length };
    }
}

void pmm_reclaim_boot_memory(void) {
    u64 before = total_pages;
    for (int i = 0; i < nboot_ranges; i++) add_spare(boot_ranges[i].s, boot_ranges[i].e);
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
        if (!(gfp & GFP_USER) || free_page_count > 96)
            for (int z = gfp & GFP_DMA32 ? 0 : 1; z >= 0 && !p; z--) {
                // Interrupt handlers find enough at hand; only when they do not, they have to do this themselves.
                if (zones[z].nfree < 2048 && !(gfp & GFP_ATOMIC)) use_spare(z);
                do p = zone_alloc(&zones[z], order);
                while (!p && use_spare(z));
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
