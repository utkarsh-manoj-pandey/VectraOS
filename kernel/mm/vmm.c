// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual memory: kernel mappings, per-process address spaces, demand paging, copy-on-write, TLB shootdown and the
// compressed-RAM tier that lets small machines keep more in memory.
#include "fs.h"
#include "../../third_party/limine-protocol/limine.h"

#define VMALLOC_BASE 0xffffe00000000000UL
#define KSTACK_BASE  0xffffe80000000000UL
#define MMIO_BASE    0xfffff00000000000UL

extern volatile struct limine_memmap_request memmap_request;
extern char __text_start[], __text_end[], __rodata_start[], __rodata_end[], __data_start[], __kernel_end[],
    __kernel_start[];
long copy_user_raw(void *dst, const void *src, size_t n);
long clear_user_raw(void *dst, size_t n);

u64 kernel_pml4_phys;
struct list all_mms = LIST_INIT(all_mms);
static struct page *zero_page;
u64 zram_orig_bytes, zram_comp_bytes;

u64 virt_to_phys(const void *v) {
    u64 a = (u64)v;
    return a >= (u64)__kernel_start ? a - boot.kernel_virt + boot.kernel_phys : a - boot.hhdm;
}

// ---- page table plumbing ------------------------------------------------------------------------
static u64 *table(u64 entry) { return phys_to_virt(entry & PTE_ADDR); }

static u64 *walk(u64 pml4, u64 va, bool create, u64 upper) {
    u64 *t = phys_to_virt(pml4);
    for (int sh = 39; sh > 12; sh -= 9) {
        u64 *e = &t[(va >> sh) & 511];
        if (!(*e & PTE_P)) {
            if (!create) return NULL;
            struct page *p = alloc_page(GFP_ZERO);
            if (!p) return NULL;
            *e = page_to_phys(p) | PTE_P | PTE_W | upper;
        } else if (*e & PTE_PS) {
            return NULL;
        }
        t = table(*e);
    }
    return &t[(va >> 12) & 511];
}

static u64 cache_bits(int cache) {
    return cache == CACHE_UC ? PTE_PCD | PTE_PWT : cache == CACHE_WC ? PTE_PAT | PTE_PWT : 0;
}

static void kmap_range(u64 va, u64 pa, u64 len, u64 flags, bool big) {
    u64 nx = cpu_feat.nx ? ~0UL : ~PTE_NX;
    flags = (flags | PTE_P) & nx;
    while (len) {
        if (big && !((va | pa) & (GB - 1)) && len >= GB && cpu_feat.gb_pages) {
            u64 *t = phys_to_virt(kernel_pml4_phys), *e = &t[(va >> 39) & 511];
            if (!(*e & PTE_P)) *e = page_to_phys(alloc_page(GFP_ZERO)) | PTE_P | PTE_W;
            u64 *pd = &table(*e)[(va >> 30) & 511];
            if (!(*pd & PTE_P)) {
                *pd = pa | flags | PTE_PS;
                va += GB;
                pa += GB;
                len -= GB;
                continue;
            }
        }
        if (big && !((va | pa) & (2 * MB - 1)) && len >= 2 * MB) {
            u64 *t = phys_to_virt(kernel_pml4_phys);
            for (int sh = 39; sh > 21; sh -= 9) {
                u64 *e = &t[(va >> sh) & 511];
                if (!(*e & PTE_P)) *e = page_to_phys(alloc_page(GFP_ZERO)) | PTE_P | PTE_W;
                t = table(*e);
            }
            u64 *pd = &t[(va >> 21) & 511];
            if (!(*pd & PTE_P)) {
                *pd = pa | flags | PTE_PS;
                va += 2 * MB;
                pa += 2 * MB;
                len -= 2 * MB;
                continue;
            }
        }
        u64 *pte = walk(kernel_pml4_phys, va, true, 0);
        if (!pte) panic("out of memory for kernel page tables");
        *pte = pa | flags;
        va += PAGE_SIZE;
        pa += PAGE_SIZE;
        len -= MIN(len, PAGE_SIZE);
    }
}

void vmm_init(void) {
    struct limine_memmap_response *mm = memmap_request.response;
    struct page *pml4 = alloc_page(GFP_ZERO);
    u64 *top = page_virt(pml4), *old = phys_to_virt(READ_CR(3) & PTE_ADDR);
    int array = ((u64)page_array >> 39) & 511;
    top[array] = old[array];  // pmm_init() has made this part already
    kernel_pml4_phys = page_to_phys(pml4);
    // Processes copy the kernel half of the top-level table, so every slot the kernel will ever use must exist now.
    u64 hi = max_pfn << PAGE_SHIFT;
    for (u64 i = 0; i < mm->entry_count; i++)
        if (mm->entries[i]->type != LIMINE_MEMMAP_RESERVED && mm->entries[i]->type != LIMINE_MEMMAP_BAD_MEMORY)
            hi = MAX(hi, mm->entries[i]->base + mm->entries[i]->length);
    for (u64 s = (boot.hhdm >> 39) & 511; s <= (((boot.hhdm + hi) >> 39) & 511); s++)
        top[s] = page_to_phys(alloc_page(GFP_ZERO)) | PTE_P | PTE_W;
    const u64 fixed[] = { VMALLOC_BASE, KSTACK_BASE, MMIO_BASE, (u64)__kernel_start };
    for (u32 i = 0; i < ARRAY_LEN(fixed); i++) {
        u64 *e = &top[(fixed[i] >> 39) & 511];
        if (!*e) *e = page_to_phys(alloc_page(GFP_ZERO)) | PTE_P | PTE_W;
    }
    for (u64 i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_RESERVED || e->type == LIMINE_MEMMAP_BAD_MEMORY ||
            e->type == LIMINE_MEMMAP_FRAMEBUFFER)
            continue;
        u64 s = ALIGN_DOWN(e->base, PAGE_SIZE), t = ALIGN_UP(e->base + e->length, PAGE_SIZE);
        kmap_range(boot.hhdm + s, s, t - s, PTE_W | PTE_NX | PTE_G, true);
    }
    u64 kv = boot.kernel_virt, kp = boot.kernel_phys;  // W^X for the kernel image itself
    kmap_range((u64)__text_start, (u64)__text_start - kv + kp, __text_end - __text_start, PTE_G, false);
    kmap_range(
        (u64)__rodata_start, (u64)__rodata_start - kv + kp, __rodata_end - __rodata_start, PTE_NX | PTE_G, false);
    kmap_range(
        (u64)__data_start, (u64)__data_start - kv + kp, __kernel_end - __data_start, PTE_W | PTE_NX | PTE_G, false);
    WRITE_CR(3, kernel_pml4_phys);
    zero_page = alloc_page(GFP_ZERO);
    zero_page->flags |= PG_RESERVED;
    zero_page->refs = 1 << 30;
}

void *mmio_map(u64 phys, size_t len, int cache) {
    static u64 next = MMIO_BASE;
    u64 off = phys & (PAGE_SIZE - 1), sz = ALIGN_UP(len + off, PAGE_SIZE);
    if (sz >= 2 * MB) next = ALIGN_UP(next, 2 * MB) + ((phys - off) & (2 * MB - 1));
    u64 va = next;
    next += sz + PAGE_SIZE;  // guard gap
    kmap_range(va, phys - off, sz, PTE_W | PTE_NX | cache_bits(cache), false);
    return (void *)(va + off);
}

void *vmalloc(size_t n) {
    static u64 next = VMALLOC_BASE;
    u64 sz = ALIGN_UP(n, PAGE_SIZE) + PAGE_SIZE;  // first page stores the size
    u64 va = next;
    for (u64 o = 0; o < sz; o += PAGE_SIZE) {
        struct page *p = alloc_page(GFP_ZERO);
        u64 *pte = p ? walk(kernel_pml4_phys, va + o, true, 0) : NULL;
        if (!pte) {
            if (p) page_put(p);
            *(u64 *)va = o;
            if (o) vfree((void *)(va + PAGE_SIZE));
            return NULL;
        }
        *pte = page_to_phys(p) | PTE_P | PTE_W | (cpu_feat.nx ? PTE_NX : 0);
        if (!o) *(u64 *)va = sz;
    }
    next += sz + PAGE_SIZE;
    return (void *)(va + PAGE_SIZE);
}

void vfree(void *p) {
    if (!p) return;
    u64 va = (u64)p - PAGE_SIZE, sz = *(u64 *)va;
    for (u64 o = 0; o < sz; o += PAGE_SIZE) {
        u64 *pte = walk(kernel_pml4_phys, va + o, false, 0);
        struct page *pg = phys_to_page(*pte & PTE_ADDR);
        *pte = 0;
        invlpg(va + o);
        page_put(pg);
    }
    // Addresses are never reused, so stale entries in other CPUs' TLBs are harmless.
}

static u64 *free_stacks;  // the top word of each points to the next one: their addresses stay mapped for good

void *kstack_alloc(void) {
    static u64 next = KSTACK_BASE;
    u64 f = irq_save();
    u64 *t = free_stacks;
    if (t) free_stacks = (u64 *)t[-1];
    irq_restore(f);
    if (t) return t;
    u64 va = next + PAGE_SIZE;  // unmapped guard page below
    for (u64 o = 0; o < KSTACK_SIZE; o += PAGE_SIZE) {
        struct page *p = alloc_page(GFP_ZERO);
        u64 *pte = p ? walk(kernel_pml4_phys, va + o, true, 0) : NULL;
        if (!pte) return NULL;
        *pte = page_to_phys(p) | PTE_P | PTE_W | (cpu_feat.nx ? PTE_NX : 0);
    }
    next += KSTACK_SIZE + PAGE_SIZE;
    return (void *)(va + KSTACK_SIZE);
}

void kstack_free(void *top) {
    u64 f = irq_save();
    ((u64 *)top)[-1] = (u64)free_stacks;
    free_stacks = top;
    irq_restore(f);
}

// ---- TLB shootdown ------------------------------------------------------------------------------
// Interrupts are off. The number is read first: what is asked for from here on needs another flush. An interrupt that
// comes after its request was already met while waiting for the lock has nothing left to do.
void tlb_ipi(void) {
    struct cpu *c = this_cpu();
    u32 want = __atomic_load_n(&c->tlb_want, __ATOMIC_SEQ_CST);
    if (want == c->tlb_done) return;
    WRITE_CR(3, READ_CR(3));
    __atomic_store_n(&c->tlb_done, want, __ATOMIC_SEQ_CST);
}

void tlb_flush_all_cpus(struct mm *mm) {
    struct cpu *me = this_cpu();
    if (me->mm == mm) WRITE_CR(3, READ_CR(3));
    bool sent = false;
    for (int i = 0; i < ncpus; i++) {
        struct cpu *c = &cpus[i];
        if (c == me || !c->online || READ_ONCE(c->mm) != mm) continue;
        __atomic_store_n(&c->tlb_want, c->tlb_want + 1, __ATOMIC_SEQ_CST);
        lapic_ipi(c->lapic, VEC_TLB);
        sent = true;
    }
    // CPUs waiting for the kernel lock look at tlb_want themselves, so this cannot deadlock.
    if (sent)
        for (int i = 0; i < ncpus; i++)
            if (&cpus[i] != me)
                while (cpus[i].tlb_done != cpus[i].tlb_want) cpu_relax();
}

void mm_activate(struct mm *mm) {
    struct cpu *c = this_cpu();
    if (c->mm == mm && mm) return;
    WRITE_ONCE(c->mm, mm);
    WRITE_CR(3, mm ? mm->pml4_phys : kernel_pml4_phys);
}

// ---- compressed pages ---------------------------------------------------------------------------
struct zobj {
    u32 refs;
    u32 len;
    u8 data[];
};

static struct zobj *pte_zobj(u64 e) { return phys_to_virt(e >> 8); }

static void zobj_put(struct zobj *z) {
    if (--z->refs) return;
    zram_orig_bytes -= PAGE_SIZE;
    zram_comp_bytes -= z->len;
    kfree(z);
}

// ---- areas (sorted array of vmas) ---------------------------------------------------------------
static int vma_index(struct mm *mm, u64 addr) {  // first vma with end > addr
    int lo = 0, hi = mm->nvma;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (mm->vmas[m]->end > addr) hi = m;
        else lo = m + 1;
    }
    return lo;
}

struct vma *vma_find(struct mm *mm, u64 addr) {
    int i = vma_index(mm, addr);
    return i < mm->nvma && mm->vmas[i]->start <= addr ? mm->vmas[i] : NULL;
}

static int vma_insert_at(struct mm *mm, int i, struct vma *v) {
    if (mm->nvma == mm->cap) {
        int nc = mm->cap ? mm->cap * 2 : 32;
        struct vma **n = krealloc(mm->vmas, nc * sizeof(*n));
        if (!n) return -ENOMEM;
        mm->vmas = n;
        mm->cap = nc;
    }
    memmove(&mm->vmas[i + 1], &mm->vmas[i], (mm->nvma - i) * sizeof(*mm->vmas));
    mm->vmas[i] = v;
    mm->nvma++;
    return 0;
}

static void count_mapping(struct vma *v, int n) {
    if (!v->file) return;
    v->file->inode->mapcount += n;
    if ((v->flags & VM_SHARED) && (v->file->flags & O_ACCMODE) == O_RDWR) v->file->inode->wmaps += n;
}

static bool sealed(struct file *f) { return f->inode->seals & (F_SEAL_WRITE | F_SEAL_FUTURE_WRITE); }

static struct vma *vma_detach(struct mm *mm, int i, struct vma *next) {
    struct vma *v = mm->vmas[i];
    memmove(&mm->vmas[i], &mm->vmas[i + 1], (mm->nvma - i - 1) * sizeof(*mm->vmas));
    mm->nvma--;
    count_mapping(v, -1);
    v->next = next;
    return v;
}

// May sleep: the last user of a deleted file has to wait for the disk.
static void vmas_release(struct vma *v) {
    for (struct vma *next; v; v = next) {
        next = v->next;
        if (v->file) file_put(v->file);
        kfree(v);
    }
}

static void vma_remove_at(struct mm *mm, int i) { vmas_release(vma_detach(mm, i, NULL)); }

static bool mergeable(struct vma *a, struct vma *b) {
    return a->end == b->start && a->prot == b->prot && a->flags == b->flags && a->file == b->file &&
        (a->file || (a->flags & VM_PFN) ? a->off + (a->end - a->start) == b->off : true);
}

static void vma_merge_around(struct mm *mm, int i) {
    if (i + 1 < mm->nvma && mergeable(mm->vmas[i], mm->vmas[i + 1])) {
        mm->vmas[i]->end = mm->vmas[i + 1]->end;
        vma_remove_at(mm, i + 1);
    }
    if (i > 0 && mergeable(mm->vmas[i - 1], mm->vmas[i])) {
        mm->vmas[i - 1]->end = mm->vmas[i]->end;
        vma_remove_at(mm, i);
    }
}

static int vma_split(struct mm *mm, int i, u64 at) {  // [start,at) stays at i, [at,end) becomes i+1
    struct vma *v = mm->vmas[i], *n = kmalloc(sizeof(*n));
    if (!n) return -ENOMEM;
    *n = *v;
    n->start = at;
    if (v->file || (v->flags & VM_PFN)) n->off += at - v->start;
    int e = vma_insert_at(mm, i + 1, n);
    if (e) {
        kfree(n);
        return e;
    }
    if (n->file) file_get(n->file);
    count_mapping(n, 1);
    v->end = at;
    return 0;
}

// Split so that [start,end) is covered by whole vmas; returns the index of the first one.
static int vma_isolate(struct mm *mm, u64 start, u64 end) {
    int i = vma_index(mm, start);
    if (i < mm->nvma && mm->vmas[i]->start < start) {
        int e = vma_split(mm, i, start);
        if (e) return e;
        i++;
    }
    for (int j = i; j < mm->nvma && mm->vmas[j]->start < end; j++)
        if (mm->vmas[j]->end > end) {
            int e = vma_split(mm, j, end);
            if (e) return e;
            break;
        }
    return i;
}

static u64 find_gap(struct mm *mm, u64 len, u64 hint) {
    if (hint) {
        hint = ALIGN_UP(hint, PAGE_SIZE);
        int i = vma_index(mm, hint);
        if (hint >= 0x10000 && hint + len <= USER_TOP && hint + len > hint &&
            (i == mm->nvma || mm->vmas[i]->start >= hint + len))
            return hint;
    }
    u64 top = mm->mmap_top;
    for (int i = vma_index(mm, top - 1) - (vma_find(mm, top - 1) ? 0 : 1); i >= -1; i--) {
        if (i >= 0 && mm->vmas[i]->start >= top) continue;
        u64 floor = i >= 0 ? mm->vmas[i]->end : 0x10000;
        if (floor < top && top - floor >= len) return top - len;
        if (i < 0) break;
        top = MIN(top, mm->vmas[i]->start);
    }
    return 0;
}

// ---- unmapping ----------------------------------------------------------------------------------
struct gather {
    struct mm *mm;
    int n;
    struct page *pg[128];
};

static void gather_flush(struct gather *g) {
    if (!g->n) return;
    tlb_flush_all_cpus(g->mm);
    for (int i = 0; i < g->n; i++) page_put(g->pg[i]);
    g->n = 0;
}

typedef void (*pte_fn)(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg);

static void for_each_pte(struct mm *mm, struct vma *v, u64 start, u64 end, pte_fn fn, void *arg) {
    u64 *t4 = phys_to_virt(mm->pml4_phys);
    for (u64 va = start; va < end;) {
        u64 e = t4[(va >> 39) & 511];
        if (!(e & PTE_P)) {
            va = ALIGN_DOWN(va, 1UL << 39) + (1UL << 39);
            continue;
        }
        e = table(e)[(va >> 30) & 511];
        if (!(e & PTE_P)) {
            va = ALIGN_DOWN(va, 1UL << 30) + (1UL << 30);
            continue;
        }
        e = table(e)[(va >> 21) & 511];
        if (!(e & PTE_P)) {
            va = ALIGN_DOWN(va, 1UL << 21) + (1UL << 21);
            continue;
        }
        u64 *pt = table(e), stop = MIN(end, ALIGN_DOWN(va, 1UL << 21) + (1UL << 21));
        for (; va < stop; va += PAGE_SIZE) {
            u64 *p = &pt[(va >> 12) & 511];
            if (*p) fn(mm, v, va, p, arg);
        }
    }
}

static void tally_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    u64 *n = arg, e = *pte;
    if (e & PTE_P) n[!(e & PTE_SPECIAL) && !(phys_to_page(e & PTE_ADDR)->flags & PG_ANON)] += !(e & PTE_SPECIAL);
    else if (e & PTE_SWAP) n[2]++;
}

void mm_tally(struct mm *mm, struct vma *v, u64 n[3]) {
    if (!(v->flags & VM_PFN)) for_each_pte(mm, v, v->start, v->end, tally_pte, n);
}

static void sync_dirty(struct vma *v, u64 e) {
    if (v && v->file && (v->flags & VM_SHARED) && (e & PTE_D)) {
        struct page *p = phys_to_page(e & PTE_ADDR);
        if (!(p->flags & PG_DIRTY)) {
            page_dirty(p);
            v->file->inode->mtime = v->file->inode->ctime = now_timespec();
            inode_mark_dirty(v->file->inode);
        }
    }
}

static void first_write(struct vma *v, u64 e) {  // to a page of a shared file
    struct inode *i = v->file->inode;
    sync_dirty(v, e);
    i->mtime = i->ctime = now_timespec();
    inode_mark_dirty(i);
}

static void zap_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)va;
    struct gather *g = arg;
    u64 e = __atomic_exchange_n(pte, 0, __ATOMIC_SEQ_CST);  // another processor may set PTE_D at any moment
    if (!(e & PTE_P)) {
        if (e & PTE_SWAP) zobj_put(pte_zobj(e));
        return;
    }
    if (e & PTE_SPECIAL) {
        if (g->n < 128) {
            page_get(zero_page);
            g->pg[g->n++] = zero_page;
        }
        return;
    }
    sync_dirty(v, e);
    mm->rss--;
    if (g->n == 128) gather_flush(g);
    g->pg[g->n++] = phys_to_page(e & PTE_ADDR);
}

static void zap_range(struct mm *mm, struct vma *v, u64 start, u64 end) {
    struct gather g = { mm, 0, {} };
    for_each_pte(mm, v, start, end, zap_pte, &g);
    gather_flush(&g);
}

// Empties a range without sleeping, so that no other thread can use it before the caller has done what it wants there.
// The areas are added to *gone. They must be released when the list of areas is no longer looked at.
static int take_out(struct mm *mm, u64 addr, u64 len, struct vma **gone) {
    if ((addr & ~PAGE_MASK) || !len || addr + len < addr || addr + len > USER_TOP) return -EINVAL;
    len = ALIGN_UP(len, PAGE_SIZE);
    int i = vma_isolate(mm, addr, addr + len);
    if (i < 0) return i;
    while (i < mm->nvma && mm->vmas[i]->start < addr + len) {
        zap_range(mm, mm->vmas[i], mm->vmas[i]->start, mm->vmas[i]->end);
        *gone = vma_detach(mm, i, *gone);
    }
    return 0;
}

long mm_munmap(struct mm *mm, u64 addr, u64 len) {
    struct vma *gone = NULL;
    int e = take_out(mm, addr, len, &gone);
    vmas_release(gone);
    return e;
}

// ---- creating mappings --------------------------------------------------------------------------
static int vma_add(struct mm *mm, u64 addr, u64 len, u32 prot, u32 flags, struct file *f, u64 off) {
    struct vma *v = kmalloc(sizeof(*v));
    if (!v) return -ENOMEM;
    *v = (struct vma){ addr, addr + len, prot, flags, f, off, NULL };
    int i = vma_index(mm, addr), e = vma_insert_at(mm, i, v);
    if (e) {
        kfree(v);
        return e;
    }
    if (f) file_get(f);
    count_mapping(v, 1);
    vma_merge_around(mm, i);
    return 0;
}

static long map_area(
    struct mm *mm, u64 addr, u64 len, int prot, int flags, struct file *f, u64 off, struct vma **gone) {
    if (!len || len > USER_TOP) return len ? -ENOMEM : -EINVAL;
    if (off & ~PAGE_MASK) return -EINVAL;
    len = ALIGN_UP(len, PAGE_SIZE);
    int type = flags & 3;
    if (type == 0) return -EINVAL;
    bool shared = type != MAP_PRIVATE;
    if (f) {
        int acc = f->flags & O_ACCMODE;
        if (prot & PROT_EXEC && f->inode->sb && f->inode->sb->noexec) return -EPERM;
        if (acc == O_WRONLY || (shared && (prot & PROT_WRITE) && acc != O_RDWR)) return -EACCES;
        if (shared && (prot & PROT_WRITE) && f->inode && sealed(f)) return -EPERM;
    }
    if (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) {
        if ((addr & ~PAGE_MASK) || addr < 0x1000 || addr + len > USER_TOP || addr + len < addr)
            return addr & ~PAGE_MASK ? -EINVAL : -ENOMEM;
        int i = vma_index(mm, addr);
        if ((flags & MAP_FIXED_NOREPLACE) && i < mm->nvma && mm->vmas[i]->start < addr + len) return -EEXIST;
        int e = take_out(mm, addr, len, gone);
        if (e) return e;
    } else {
        addr = find_gap(mm, len, addr);
        if (!addr) return -ENOMEM;
    }
    if (f && f->ops->mmap) {
        int e = f->ops->mmap(f, mm, &addr, len, prot, flags, off);
        return e ? e : (long)addr;
    }
    struct file *anon = NULL;
    if (!f && shared) {  // shared anonymous memory is an unnamed memory file
        anon = f = memfd_new("anon", 0);
        if (IS_ERR(f)) return PTR_ERR(f);
        vfs_truncate(f->inode, len, false);
        off = 0;
    } else if (f && !S_ISREG(f->inode->mode)) {
        return -ENODEV;
    }
    int e = vma_add(mm, addr, len, prot & 7, shared ? VM_SHARED : 0, f, f ? off : 0);
    if (anon) file_put(anon);
    return e ? e : (long)addr;
}

long mm_mmap(struct mm *mm, u64 addr, u64 len, int prot, int flags, struct file *f, u64 off) {
    struct vma *gone = NULL;
    long r = map_area(mm, addr, len, prot, flags, f, off, &gone);
    vmas_release(gone);
    if (r > 0 && (flags & MAP_POPULATE))
        for (u64 a = r; a < r + len; a += PAGE_SIZE)
            if (mm_fault(mm, a, prot & PROT_WRITE ? 2 : 0) || !breathe()) break;
    return r;
}

int mm_map_pfn(struct mm *mm, u64 *addr, u64 phys, u64 len, int prot, u32 vmflags) {
    len = ALIGN_UP(len, PAGE_SIZE);
    int e = vma_add(mm, *addr, len, prot & 3, VM_SHARED | VM_PFN | vmflags, NULL, phys);
    if (e) return e;
    u64 bits = PTE_P | PTE_U | PTE_SPECIAL | (prot & PROT_WRITE ? PTE_W : 0) | (cpu_feat.nx ? PTE_NX : 0) |
        cache_bits(vmflags & VM_WC ? CACHE_WC : CACHE_UC);
    for (u64 o = 0; o < len; o += PAGE_SIZE) {
        u64 *pte = walk(mm->pml4_phys, *addr + o, true, PTE_U);
        if (!pte) return -ENOMEM;
        *pte = (phys + o) | bits;
    }
    return 0;
}

static u64 prot_bits(u32 prot) {
    u64 b = PTE_P | PTE_A;
    if (prot & 7) b |= PTE_U;  // PROT_NONE keeps the page but hides it from user mode
    if (!(prot & PROT_EXEC) && cpu_feat.nx) b |= PTE_NX;
    return b;
}

static void protect_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)mm;
    (void)va;
    (void)arg;
    if (!(*pte & PTE_P)) return;
    u64 e = __atomic_exchange_n(pte, 0, __ATOMIC_SEQ_CST);  // see zap_pte
    sync_dirty(v, e);
    u64 keep = e & (PTE_ADDR | PTE_SPECIAL | PTE_D | PTE_PCD | PTE_PWT | PTE_PAT);
    if ((v->prot & PROT_WRITE) && (e & PTE_W)) keep |= PTE_W;  // gaining write access goes through a fault
    *pte = keep | prot_bits(v->prot);
}

long mm_mprotect(struct mm *mm, u64 addr, u64 len, int prot) {
    if (addr & ~PAGE_MASK) return -EINVAL;
    len = ALIGN_UP(len, PAGE_SIZE);
    if (!len) return 0;
    u64 end = addr + len, at = addr;
    for (int i = vma_index(mm, addr); at < end; i++) {
        if (i >= mm->nvma || mm->vmas[i]->start > at) return -ENOMEM;
        struct vma *v = mm->vmas[i];
        if ((prot & PROT_WRITE) && !(v->prot & PROT_WRITE) && v->file && (v->flags & VM_SHARED) &&
            ((v->file->flags & O_ACCMODE) != O_RDWR || sealed(v->file)))
            return -EACCES;
        at = v->end;
    }
    int i = vma_isolate(mm, addr, end);
    if (i < 0) return i;
    for (int j = i; j < mm->nvma && mm->vmas[j]->start < end; j++) {
        if (mm->vmas[j]->prot == (u32)(prot & 7)) continue;
        mm->vmas[j]->prot = prot & 7;
        for_each_pte(mm, mm->vmas[j], mm->vmas[j]->start, mm->vmas[j]->end, protect_pte, NULL);
    }
    tlb_flush_all_cpus(mm);
    for (int j = MIN(i + 1, mm->nvma - 1); j >= MAX(i - 1, 0); j--)
        if (j < mm->nvma) vma_merge_around(mm, j);
    return 0;
}

long mm_brk(struct mm *mm, u64 brk) {
    if (brk < mm->brk_start || brk > USER_TOP) return mm->brk;
    u64 o = ALIGN_UP(mm->brk, PAGE_SIZE), n = ALIGN_UP(brk, PAGE_SIZE);
    if (n > o) {
        int i = vma_index(mm, o);
        if (i < mm->nvma && mm->vmas[i]->start < n + PAGE_SIZE) return mm->brk;
        if (vma_add(mm, o, n - o, PROT_READ | PROT_WRITE, 0, NULL, 0)) return mm->brk;
    }
    mm->brk = brk;
    if (n < o) mm_munmap(mm, n, o - n);
    return brk;
}

struct copying {
    struct mm *to;
    bool failed;
    s64 shift;
};

static void move_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)v;
    struct copying *c = arg;
    u64 *dst = walk(mm->pml4_phys, va + c->shift, true, PTE_U);
    if (!dst) {
        c->failed = true;
        return;
    }
    *dst = *pte;  // read after walk(): its allocation may have compressed this very page
    *pte = 0;
}

long mm_mremap(struct mm *mm, u64 old, u64 olen, u64 nlen, int flags, u64 naddr) {
    if ((old & ~PAGE_MASK) || !nlen || !olen || olen > USER_TOP || nlen > USER_TOP || flags & ~3 || flags == 2)
        return -EINVAL;
    olen = ALIGN_UP(olen, PAGE_SIZE);
    nlen = ALIGN_UP(nlen, PAGE_SIZE);
    struct vma *v = vma_find(mm, old);
    if (!v || old + olen > v->end) return -EFAULT;
    if (v->flags & VM_PFN) return -EINVAL;
    struct vma *gone = NULL;
    if (!(flags & 2)) {  // not MREMAP_FIXED
        if (nlen <= olen) {
            if (nlen < olen) mm_munmap(mm, old + nlen, olen - nlen);
            return old;
        }
        int i = vma_index(mm, old);
        if (old + olen == v->end && old + nlen <= USER_TOP &&
            (i + 1 >= mm->nvma || mm->vmas[i + 1]->start >= old + nlen)) {
            v->end = old + nlen;
            return old;
        }
        if (!(flags & 1)) return -ENOMEM;
        naddr = find_gap(mm, nlen, 0);
        if (!naddr) return -ENOMEM;
    } else {
        if ((naddr & ~PAGE_MASK) || naddr > USER_TOP - nlen || (naddr < old + olen && naddr + nlen > old))
            return -EINVAL;
        int e = take_out(mm, naddr, nlen, &gone);
        if (e) return e;
        v = vma_find(mm, old);
    }
    struct vma c = *v;
    u64 off = c.file ? c.off + (old - c.start) : 0;
    int e = vma_add(mm, naddr, nlen, c.prot, c.flags, c.file, off);
    if (!e) {
        struct copying m = { .shift = naddr - old };
        for_each_pte(mm, NULL, old, old + MIN(olen, nlen), move_pte, &m);
        tlb_flush_all_cpus(mm);
        e = m.failed ? -ENOMEM : take_out(mm, old, olen, &gone);
    }
    vmas_release(gone);
    return e ? e : (long)naddr;
}

long mm_madvise(struct mm *mm, u64 addr, u64 len, int advice) {
    if (addr & ~PAGE_MASK) return -EINVAL;
    len = ALIGN_UP(len, PAGE_SIZE);
    if (advice != 4 && advice != 8) return (advice >= 0 && advice <= 25) ? 0 : -EINVAL;
    for (int i = vma_index(mm, addr); i < mm->nvma && mm->vmas[i]->start < addr + len; i++) {
        struct vma *v = mm->vmas[i];
        if (v->flags & VM_PFN) return -EINVAL;
        zap_range(mm, v, MAX(addr, v->start), MIN(addr + len, v->end));
    }
    return 0;
}

static void msync_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)mm;
    (void)va;
    (void)arg;
    if ((*pte & (PTE_P | PTE_D)) == (PTE_P | PTE_D)) sync_dirty(v, __atomic_fetch_and(pte, ~PTE_D, __ATOMIC_SEQ_CST));
}

long mm_msync(struct mm *mm, u64 addr, u64 len) {
    u64 end = addr + ALIGN_UP(len, PAGE_SIZE);
    // Writing sleeps, and the list of areas may change meanwhile: go on by address.
    for (int i; (i = vma_index(mm, addr)) < mm->nvma && mm->vmas[i]->start < end;) {
        struct vma *v = mm->vmas[i];
        u64 from = MAX(addr, v->start);
        addr = v->end;
        if (!v->file || !(v->flags & VM_SHARED)) continue;
        for_each_pte(mm, v, from, MIN(end, v->end), msync_pte, NULL);
        tlb_flush_all_cpus(mm);
        struct inode *ino = iget(v->file->inode);
        int e = ino->ops && ino->ops->writeback ? ino->ops->writeback(ino) : 0;
        iput(ino);
        if (e) return e;
    }
    return 0;
}

long mm_mincore(struct mm *mm, u64 addr, u64 len, u8 *vec) {
    for (u64 o = 0; o < len; o += PAGE_SIZE) {
        if (!vma_find(mm, addr + o)) return -ENOMEM;
        u64 *p = walk(mm->pml4_phys, addr + o, false, 0);
        u8 v = p && (*p & PTE_P);
        if (copy_to_user(vec + o / PAGE_SIZE, &v, 1)) return -EFAULT;
    }
    return 0;
}

// ---- faults -------------------------------------------------------------------------------------
int mm_fault(struct mm *mm, u64 addr, u32 err) {
    bool write = err & 2, exec = err & 16;
    struct page *held = NULL;
    int ret = 0;
    addr &= PAGE_MASK;
retry:;
    struct vma *v = vma_find(mm, addr);
    if (!v || !(v->prot & 7) || (write && !(v->prot & PROT_WRITE)) || (exec && !(v->prot & PROT_EXEC))) {
        ret = -EFAULT;
        goto out;
    }
    if (v->flags & VM_PFN) {
        ret = -EFAULT;
        goto out;
    }
    u64 *pte = walk(mm->pml4_phys, addr, true, PTE_U);
    if (!pte) {
        ret = -ENOMEM;
        goto out;
    }
    u64 e = *pte, bits = prot_bits(v->prot);

    if (e & PTE_P) {
        if (!(e & PTE_U)) { *pte = e = (e & (PTE_ADDR | PTE_D | PTE_W)) | bits; }  // was PROT_NONE
        // raced with another CPU
        if (!write || (e & PTE_W)) {
            invlpg(addr);
            goto out;
        }
        struct page *old = phys_to_page(e & PTE_ADDR);
        if ((v->flags & VM_SHARED) || ((old->flags & PG_ANON) && old->refs == 1)) {
            *pte = (e & PTE_ADDR) | bits | PTE_W | PTE_D;
            invlpg(addr);
            if (v->flags & VM_SHARED) first_write(v, *pte);
            goto out;
        }
        page_get(old);  // pin across a possible reclaim
        struct page *n = alloc_page(GFP_USER);
        if (!n) {
            page_put(old);
            ret = -ENOMEM;
            goto out;
        }
        memcpy(page_virt(n), page_virt(old), PAGE_SIZE);
        n->flags |= PG_ANON;
        anon_page_count++;
        bool there = *pte & PTE_P;  // unless the allocation has just taken this very page out of the table
        // Every processor has to forget the old page before the first one can see the new one. The other way round one
        // thread writes to the new page while another still reads the old one, and misses what it was just told about.
        *pte = 0;
        tlb_flush_all_cpus(mm);
        *pte = page_to_phys(n) | bits | PTE_W | PTE_D;
        if (there) page_put(old);
        else mm_count_page(mm);
        page_put(old);
        goto out;
    }
    if (e & PTE_SWAP) {
        struct page *n = alloc_page(GFP_USER);
        if (!n) {
            ret = -ENOMEM;
            goto out;
        }
        e = *pte;  // allocation may have reclaimed
        struct zobj *z = pte_zobj(e);
        if (lz4_decompress(z->data, z->len, page_virt(n), PAGE_SIZE) != (int)PAGE_SIZE)
            panic("compressed page corrupted");
        zobj_put(z);
        n->flags |= PG_ANON;
        anon_page_count++;
        mm_count_page(mm);
        *pte = page_to_phys(n) | bits | (v->prot & PROT_WRITE ? PTE_W | PTE_D : 0);
        goto out;
    }
    if (!v->file) {
        struct page *n = zero_page;
        if (write) {
            n = alloc_page(GFP_ZERO | GFP_USER);
            if (!n) {
                ret = -ENOMEM;
                goto out;
            }
            n->flags |= PG_ANON;
            anon_page_count++;
        } else {
            page_get(n);
        }
        mm_count_page(mm);
        *pte = page_to_phys(n) | bits | (write ? PTE_W | PTE_D : 0);
        goto out;
    }
    // File mapping. Reading the page may sleep, and the address space may change meanwhile: load it, then start over.
    struct inode *ino = v->file->inode;
    u64 idx = (addr - v->start + v->off) >> PAGE_SHIFT;
    // beyond EOF: SIGBUS
    if (idx >= DIV_ROUND_UP(ino->size, PAGE_SIZE)) {
        ret = -EIO;
        goto out;
    }
    struct page *pg = pagecache_peek(ino, idx);
    if (!pg || !(pg->flags & PG_UPTODATE)) {
        if (held) {
            page_put(held);
            held = NULL;
        }
        struct file *f = file_get(v->file);
        held = pagecache_get(ino, idx, true);
        file_put(f);
        current->majflt++;
        if (IS_ERR(held)) {
            ret = PTR_ERR(held) == -ENOMEM ? -ENOMEM : -EIO;
            held = NULL;
            goto out;
        }
        goto retry;
    }
    pg->flags |= PG_REFERENCED;
    if (v->flags & VM_SHARED) {
        page_get(pg);
        *pte = page_to_phys(pg) | bits | (write ? PTE_W | PTE_D : 0);
        if (write) first_write(v, *pte);
    } else if (write) {
        page_get(pg);
        struct page *n = alloc_page(GFP_USER);
        if (!n) {
            page_put(pg);
            ret = -ENOMEM;
            goto out;
        }
        memcpy(page_virt(n), page_virt(pg), PAGE_SIZE);
        page_put(pg);
        n->flags |= PG_ANON;
        anon_page_count++;
        *pte = page_to_phys(n) | bits | PTE_W | PTE_D;
    } else {
        page_get(pg);
        *pte = page_to_phys(pg) | bits;
    }
    mm_count_page(mm);
    // Map neighbouring cached pages too: saves most of the faults while a program starts.
    if (!write && !(v->flags & VM_SHARED))
        for (int i = 1; i < 16; i++) {
            u64 a = addr + i * PAGE_SIZE;
            if (a >= v->end || !(a & (2 * MB - 1))) break;
            struct page *q = pagecache_peek(ino, idx + i);
            if (pte[i] || !q || !(q->flags & PG_UPTODATE) || idx + i >= DIV_ROUND_UP(ino->size, PAGE_SIZE)) break;
            page_get(q);
            pte[i] = page_to_phys(q) | (bits & ~PTE_A);
            mm_count_page(mm);
        }

out:
    if (held) page_put(held);
    current->minflt++;
    return ret;
}

bool mm_user_phys(struct mm *mm, u64 addr, u64 *phys) {
    u64 *p = walk(mm->pml4_phys, addr, false, 0);
    if (!p || !(*p & PTE_P)) return false;
    *phys = (*p & PTE_ADDR) | (addr & ~PAGE_MASK);
    return true;
}

// ---- address space lifetime ---------------------------------------------------------------------
struct mm *mm_new(void) {
    struct mm *mm = kzalloc(sizeof(*mm));
    struct page *p = alloc_page(GFP_ZERO);
    if (!mm || !p) {
        kfree(mm);
        if (p) page_put(p);
        return NULL;
    }
    mm->refs = 1;
    mm->pml4_phys = page_to_phys(p);
    memcpy((u64 *)page_virt(p) + 256, (u64 *)phys_to_virt(kernel_pml4_phys) + 256, 2048);
    u64 rnd;
    random_bytes(&rnd, sizeof(rnd));
    mm->mmap_top = USER_TOP - 16 * MB - ((rnd & 0xffffff) << PAGE_SHIFT);  // 36 bits of ASLR
    list_add_tail(&all_mms, &mm->link);
    return mm;
}

static void fork_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)mm;
    struct copying *c = arg;
    struct mm *nm = c->to;
    u64 *dst = c->failed ? NULL : walk(nm->pml4_phys, va, true, PTE_U);
    if (!dst) {
        c->failed = true;
        return;
    }
    u64 e = *pte;  // not before walk(): its allocation may have compressed this very page
    if (!(e & PTE_P)) {
        if (e & PTE_SWAP) {
            pte_zobj(e)->refs++;
            *dst = e;
        }
        return;
    }
    if (!(e & PTE_SPECIAL)) {
        page_get(phys_to_page(e & PTE_ADDR));
        mm_count_page(nm);
    }
    if (!(v->flags & VM_SHARED)) {
        e &= ~PTE_W;
        *pte = e;
    }
    *dst = e & ~(PTE_D * !!(v->flags & VM_SHARED));
}

struct mm *mm_fork(struct mm *old) {
    struct mm *mm = mm_new();
    if (!mm) return NULL;
    mm_set_exe(mm, old->exe);
    mm->brk_start = old->brk_start;
    mm->brk = old->brk;
    mm->mmap_top = old->mmap_top;
    mm->stack_top = old->stack_top;
    mm->arg_start = old->arg_start;
    mm->arg_end = old->arg_end;
    mm->env_start = old->env_start;
    mm->env_end = old->env_end;
    for (int i = 0; i < old->nvma; i++) {
        struct vma *v = kmalloc(sizeof(*v));
        if (!v || vma_insert_at(mm, mm->nvma, v)) {
            kfree(v);
            mm_put(mm);
            tlb_flush_all_cpus(old);
            return NULL;
        }
        *v = *old->vmas[i];
        if (v->file) file_get(v->file);
        count_mapping(v, 1);
        struct copying c = { .to = mm };
        for_each_pte(old, v, v->start, v->end, fork_pte, &c);
        if (c.failed) {
            mm_put(mm);
            tlb_flush_all_cpus(old);
            return NULL;
        }
    }
    tlb_flush_all_cpus(old);
    return mm;
}

static void free_tables(u64 phys, int level) {
    u64 *t = phys_to_virt(phys);
    if (level > 1)
        for (int i = 0; i < (level == 4 ? 256 : 512); i++)
            if (t[i] & PTE_P) free_tables(t[i] & PTE_ADDR, level - 1);
    page_put(phys_to_page(phys));
}

void mm_set_exe(struct mm *mm, struct inode *exe) {
    if (mm->exe) {
        mm->exe->writers++;
        iput(mm->exe);
    }
    mm->exe = exe ? iget(exe) : NULL;
    if (exe) exe->writers--;
}

void mm_put(struct mm *mm) {
    if (!mm || --mm->refs) return;
    while (mm->nvma) {
        struct vma *v = mm->vmas[mm->nvma - 1];
        for (u64 a = v->start; a < v->end; a += 128 * MB) {
            zap_range(mm, v, a, MIN(a + 128 * MB, v->end));
            breathe();
        }
        vma_remove_at(mm, mm->nvma - 1);
    }
    if (this_cpu()->mm == mm) mm_activate(NULL);
    mm_set_exe(mm, NULL);
    list_del(&mm->link);
    free_tables(mm->pml4_phys, 4);
    kfree(mm->vmas);
    kfree(mm);
}

void mm_unmap_file_range(struct inode *ino, u64 from) {
    if (!ino->mapcount) return;
    struct mm *mm;
    list_for_each(mm, &all_mms, link) for (int i = 0; i < mm->nvma; i++) {
        struct vma *v = mm->vmas[i];
        if (!v->file || v->file->inode != ino) continue;
        u64 first = v->off >> PAGE_SHIFT, pages = (v->end - v->start) >> PAGE_SHIFT;
        if (first + pages <= from) continue;
        zap_range(mm, v, v->start + (from > first ? (from - first) << PAGE_SHIFT : 0), v->end);
    }
}

// ---- compressed RAM -----------------------------------------------------------------------------
struct squeeze {
    struct mm *mm;
    int n;
    long scanned;
    struct {
        u64 *pte;
        u64 old;
    } v[64];
};

static void squeeze_pte(struct mm *mm, struct vma *v, u64 va, u64 *pte, void *arg) {
    (void)mm;
    (void)v;
    (void)va;
    struct squeeze *s = arg;
    s->scanned++;
    u64 e = *pte;
    if (s->n == 64 || !(e & PTE_P) || (e & PTE_SPECIAL)) return;
    struct page *p = phys_to_page(e & PTE_ADDR);
    bool file = !(p->flags & PG_ANON) && p->mapping && !(e & PTE_W);  // clean page-cache page
    if (p == zero_page || (!file && (!(p->flags & PG_ANON) || p->refs != 1))) return;
    // recently used: second chance
    if (e & PTE_A) {
        *pte = e & ~PTE_A;
        return;
    }
    if (p->flags & PG_HARD) {
        if (!(e & PTE_D)) return;
        p->flags &= ~PG_HARD;
    }
    s->v[s->n].pte = pte;
    s->v[s->n].old = e;
    s->n++;
    *pte = 0;
}

static long squeeze_finish(struct squeeze *s) {
    static u8 buf[2048];
    long freed = 0;
    if (!s->n) return 0;
    tlb_flush_all_cpus(s->mm);  // nobody can write to the victims now
    for (int i = 0; i < s->n; i++) {
        struct page *p = phys_to_page(s->v[i].old & PTE_ADDR);
        // now droppable by the page cache
        if (!(p->flags & PG_ANON)) {
            page_put(p);
            s->mm->rss--;
            continue;
        }
        u64 *w = page_virt(p);
        bool zero = true;
        for (int k = 0; k < 512 && zero; k++) zero = !w[k];
        // the next touch gets a fresh zero page
        if (zero) {
            page_put(p);
            s->mm->rss--;
            freed++;
            continue;
        }
        int n = lz4_compress((u8 *)w, PAGE_SIZE, buf, sizeof(buf) - sizeof(struct zobj));
        struct zobj *z = n ? kmalloc(sizeof(*z) + n) : NULL;
        if (!z) {
            if (!n) p->flags |= PG_HARD;
            *s->v[i].pte = s->v[i].old & ~PTE_D;  // the processor sets it again at the next write
            continue;
        }
        z->refs = 1;
        z->len = n;
        memcpy(z->data, buf, n);
        zram_orig_bytes += PAGE_SIZE;
        zram_comp_bytes += n;
        *s->v[i].pte = (virt_to_phys(z) << 8) | PTE_SWAP;
        page_put(p);
        s->mm->rss--;
        freed++;
    }
    s->n = 0;
    return freed;
}

long mm_compress_some(long want) {
    static struct squeeze s;
    long freed = 0;
    for (int pass = 0; pass < 3 && freed < want; pass++) {
        struct mm *mm;
        list_for_each(mm, &all_mms, link) {
            s.mm = mm;
            s.n = 0;
            s.scanned = 0;
            for (int i = 0; i < mm->nvma && freed < want; i++) {
                struct vma *v = mm->vmas[i];
                if (v->flags & (VM_PFN | VM_SHARED)) continue;
                for (u64 a = v->start; a < v->end && freed < want; a += 256 * KB) {
                    for_each_pte(mm, v, a, MIN(a + 256 * KB, v->end), squeeze_pte, &s);
                    freed += squeeze_finish(&s);
                }
            }
            if (freed >= want) break;
        }
    }
    return freed;
}

// ---- user memory access -------------------------------------------------------------------------
static inline bool user_ok(u64 a, size_t n) { return a + n >= a && a + n <= USER_TOP; }
static inline bool kernel_ok(u64 a) { return a >= 0xffff800000000000UL && current->kernel_io > 0; }

int copy_from_user(void *d, const void *s, size_t n) {
    if (unlikely(!user_ok((u64)s, n))) {
        if (!kernel_ok((u64)s)) return -EFAULT;
        memcpy(d, s, n);
        return 0;
    }
    user_access_begin();
    long l = copy_user_raw(d, s, n);
    user_access_end();
    return l ? -EFAULT : 0;
}

int copy_to_user(void *d, const void *s, size_t n) {
    if (unlikely(!user_ok((u64)d, n))) {
        if (!kernel_ok((u64)d)) return -EFAULT;
        memcpy(d, s, n);
        return 0;
    }
    user_access_begin();
    long l = copy_user_raw(d, s, n);
    user_access_end();
    return l ? -EFAULT : 0;
}

int clear_user(void *d, size_t n) {
    if (unlikely(!user_ok((u64)d, n))) {
        if (!kernel_ok((u64)d)) return -EFAULT;
        memset(d, 0, n);
        return 0;
    }
    user_access_begin();
    long l = clear_user_raw(d, n);
    user_access_end();
    return l ? -EFAULT : 0;
}

long strncpy_from_user(char *d, const void *s, size_t n) {
    size_t o = 0;
    while (o < n) {
        size_t c = MIN(n - o, PAGE_SIZE - (((u64)s + o) & (PAGE_SIZE - 1)));  // never touch a page past the NUL
        if (copy_from_user(d + o, (const char *)s + o, c)) return -EFAULT;
        size_t l = strnlen(d + o, c);
        if (l < c) return o + l;
        o += c;
    }
    return -ENAMETOOLONG;
}
