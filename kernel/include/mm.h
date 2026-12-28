// SPDX-License-Identifier: GPL-3.0-or-later
// Memory management: physical pages, kernel heap, address spaces.
#pragma once
#include "abi.h"

struct inode;
struct file;

// ---- physical pages -----------------------------------------------------------------------------
struct page {
    u32 flags;
    s32 refs;
    struct list lru;  // buddy free list, or the page-cache LRU
    void *mapping;    // owning inode (page cache) or slab cache
    u64 index;        // page index in the file, or buddy order while free
};

#define PG_FREE       1u  // head of a free buddy block
#define PG_SLAB       2u
#define PG_DIRTY      4u
#define PG_UPTODATE   8u
#define PG_LRU        16u
#define PG_RESERVED   32u
#define PG_REFERENCED 64u  // touched since the reclaim clock last passed
#define PG_ANON       128u
#define PG_BIG        256u  // kmalloc block larger than a slab object; index holds the order
#define PG_IOERR      512u
#define PG_LOCKED     1024u  // being read
#define PG_HARD       2048u  // compressing did not make it smaller; true until somebody writes to it again

#define GFP_ZERO   1
#define GFP_DMA32  2  // below 4 GiB, for devices with 32-bit DMA
#define GFP_ATOMIC 4  // never reclaim (interrupt context)
#define GFP_USER   8  // may fail with NULL instead of falling back to reserves

#define page_array ((struct page *)0xffffe40000000000UL)  // backed only where it describes memory in use
extern u64 max_pfn, ram_pages, total_pages, free_page_count, cached_page_count, anon_page_count, dirty_page_count;

// Contents that still have to be written to a disk. Files that live in memory only are marked as well, but not counted.
static inline void page_dirty(struct page *p) {
    dirty_page_count += (p->flags & (PG_DIRTY | PG_LRU)) == PG_LRU;
    p->flags |= PG_DIRTY;
}
static inline void page_clean(struct page *p) {
    dirty_page_count -= (p->flags & (PG_DIRTY | PG_LRU)) == (PG_DIRTY | PG_LRU);
    p->flags &= ~PG_DIRTY;
}

static inline void *phys_to_virt(u64 pa) { return (void *)(pa + boot.hhdm); }
u64 virt_to_phys(const void *va);  // HHDM or kernel image addresses only
static inline struct page *phys_to_page(u64 pa) { return &page_array[pa >> PAGE_SHIFT]; }
static inline u64 page_to_phys(const struct page *p) { return (u64)(p - page_array) << PAGE_SHIFT; }
static inline void *page_virt(const struct page *p) { return phys_to_virt(page_to_phys(p)); }

void pmm_init(void);
void pmm_reclaim_boot_memory_prepare(void);
void pmm_reclaim_boot_memory(void);
struct page *alloc_pages(int order, int gfp);
void free_pages(struct page *p, int order);
static inline struct page *alloc_page(int gfp) { return alloc_pages(0, gfp); }
static inline void page_get(struct page *p) { p->refs++; }
void page_put(struct page *p);
long reclaim_pages(long want);  // returns number freed
bool memory_low(void);
bool phys_is_ram(u64 phys);

// ---- kernel heap --------------------------------------------------------------------------------
void slab_init(void);
void *kmalloc(size_t n);
void *kzalloc(size_t n);
void *krealloc(void *p, size_t n);
void kfree(void *p);
size_t ksize(const void *p);
char *kstrdup(const char *s);
char *kstrndup(const char *s, size_t n);
void *vmalloc(size_t n);  // virtually contiguous; use for large buffers
void vfree(void *p);
void *dma_alloc(size_t n, u64 *phys);  // physically contiguous, zeroed, below 4 GiB
void dma_free(void *p, size_t n);
extern u64 kernel_heap_pages;

// ---- page tables --------------------------------------------------------------------------------
#define PTE_P       (1UL << 0)
#define PTE_W       (1UL << 1)
#define PTE_U       (1UL << 2)
#define PTE_PWT     (1UL << 3)
#define PTE_PCD     (1UL << 4)
#define PTE_A       (1UL << 5)
#define PTE_D       (1UL << 6)
#define PTE_PS      (1UL << 7)
#define PTE_PAT     (1UL << 7)  // in a 4 KiB PTE
#define PTE_G       (1UL << 8)
#define PTE_SPECIAL (1UL << 9)  // software: maps device memory, no struct page refcount
#define PTE_NX      (1UL << 63)
#define PTE_ADDR    0x000ffffffffff000UL
#define PTE_SWAP    2UL  // non-present entry holding compressed memory: (phys << 8) | 2

#define CACHE_WB 0
#define CACHE_UC 1
#define CACHE_WC 2

#define USER_TOP 0x00007ffffffff000UL

void vmm_init(void);
extern u64 kernel_pml4_phys;
void *mmio_map(u64 phys, size_t len, int cache);
void *kstack_alloc(void);  // returns the top of a guarded kernel stack
void kstack_free(void *top);
#define KSTACK_SIZE (32 * KB)

struct vma {
    u64 start, end;
    u32 prot;   // PROT_*
    u32 flags;  // VM_*
    struct file *file;
    u64 off;           // byte offset in file (or physical address for VM_PFN)
    struct vma *next;  // among those that were taken out and wait to be released
};

#define VM_SHARED 1u
#define VM_PFN    2u  // direct mapping of device memory
#define VM_WC     4u
#define VM_STACK  8u

struct mm {
    int refs;
    u64 pml4_phys;
    struct vma **vmas;  // sorted by address
    int nvma, cap;
    u64 brk_start, brk;
    u64 mmap_top;
    u64 rss, rss_peak;  // pages
    u64 arg_start, arg_end, env_start, env_end;
    u64 stack_top;
    u64 reclaim_hand;   // where the compressed-memory scanner left off
    struct inode *exe;  // the program
    struct list link;   // all address spaces
};

extern struct list all_mms;

static inline void mm_count_page(struct mm *mm) {
    if (++mm->rss > mm->rss_peak) mm->rss_peak = mm->rss;
}

struct mm *mm_new(void);
struct mm *mm_fork(struct mm *old);
void mm_set_exe(struct mm *mm, struct inode *exe);

static inline struct mm *mm_get(struct mm *mm) {
    mm->refs++;
    return mm;
}

void mm_put(struct mm *mm);
void mm_activate(struct mm *mm);                // load CR3 (NULL = kernel only)
struct vma *vma_find(struct mm *mm, u64 addr);  // containing addr, or NULL
long mm_mmap(struct mm *mm, u64 addr, u64 len, int prot, int flags, struct file *f, u64 off);
int mm_map_pfn(struct mm *mm, u64 *addr, u64 phys, u64 len, int prot, u32 vmflags);
long mm_munmap(struct mm *mm, u64 addr, u64 len);
long mm_mprotect(struct mm *mm, u64 addr, u64 len, int prot);
long mm_mremap(struct mm *mm, u64 old, u64 oldlen, u64 newlen, int flags, u64 newaddr);
long mm_madvise(struct mm *mm, u64 addr, u64 len, int advice);
long mm_brk(struct mm *mm, u64 brk);
long mm_msync(struct mm *mm, u64 addr, u64 len);
long mm_mincore(struct mm *mm, u64 addr, u64 len, u8 *vec);
int mm_fault(struct mm *mm, u64 addr, u32 err);               // 0, or -errno (EFAULT = SIGSEGV, EIO = SIGBUS)
bool mm_user_phys(struct mm *mm, u64 addr, u64 *phys);        // present mapping lookup
void mm_unmap_file_range(struct inode *ino, u64 from_index);  // truncate support
long mm_compress_some(long want);                             // move cold anonymous pages into compressed RAM
void mm_tally(struct mm *mm, struct vma *v, u64 n[3]);  // adds its pages: own ones, those of files, compressed ones
extern u64 zram_orig_bytes, zram_comp_bytes;
void tlb_flush_all_cpus(struct mm *mm);
void tlb_ipi(void);

// ---- user memory access -------------------------------------------------------------------------
int copy_from_user(void *dst, const void *usrc, size_t n);  // 0 or -EFAULT
int copy_to_user(void *udst, const void *src, size_t n);
int clear_user(void *udst, size_t n);
long strncpy_from_user(char *dst, const void *usrc, size_t n);  // length, -EFAULT or -ENAMETOOLONG
#define get_user(var, uptr) copy_from_user(&(var), (uptr), sizeof(var))
#define put_user(val, uptr)                      \
    ({                                           \
        typeof(*(uptr)) _pv = (val);             \
        copy_to_user((uptr), &_pv, sizeof(_pv)); \
    })
