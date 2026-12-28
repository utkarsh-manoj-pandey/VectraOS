// SPDX-License-Identifier: GPL-3.0-or-later
// VectraOS kernel - basic types, helpers and the printk/panic interface.
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef s64 ssize_t;

#define VECTRA_VERSION "1.1"
#define PAGE_SHIFT     12
#define PAGE_SIZE      4096UL
#define PAGE_MASK      (~(PAGE_SIZE - 1))

#define ARRAY_LEN(a)                    (sizeof(a) / sizeof((a)[0]))
#define ALIGN_UP(x, a)                  (((x) + ((typeof(x))(a) - 1)) & ~((typeof(x))(a) - 1))
#define ALIGN_DOWN(x, a)                ((x) & ~((typeof(x))(a) - 1))
#define DIV_ROUND_UP(n, d)              (((n) + (d) - 1) / (d))
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define likely(x)                       __builtin_expect(!!(x), 1)
#define unlikely(x)                     __builtin_expect(!!(x), 0)
#define barrier()                       asm volatile("" ::: "memory")
#define READ_ONCE(x)                    (*(const volatile typeof(x) *)&(x))
#define WRITE_ONCE(x, v)                (*(volatile typeof(x) *)&(x) = (v))
#define __packed                        __attribute__((packed))
#define __aligned(n)                    __attribute__((aligned(n)))
#define __noreturn                      __attribute__((noreturn))
#define __unused                        __attribute__((unused))
#define MIN(a, b)           \
    ({                      \
        typeof(a) _a = (a); \
        typeof(b) _b = (b); \
        _a < _b ? _a : _b;  \
    })
#define MAX(a, b)           \
    ({                      \
        typeof(a) _a = (a); \
        typeof(b) _b = (b); \
        _a > _b ? _a : _b;  \
    })
#define CLAMP(v, lo, hi) MIN(MAX(v, lo), hi)
#define SWAP(a, b)          \
    do {                    \
        typeof(a) _t = (a); \
        (a) = (b);          \
        (b) = _t;           \
    } while (0)

#define KB            1024UL
#define MB            (1024UL * KB)
#define GB            (1024UL * MB)
#define NSEC_PER_SEC  1000000000UL
#define NSEC_PER_MSEC 1000000UL
#define NSEC_PER_USEC 1000UL

// ---- errors encoded in pointers -----------------------------------------------------------------
#define MAX_ERRNO  4095
#define IS_ERR(p)  ((u64)(p) >= (u64) - MAX_ERRNO)
#define PTR_ERR(p) ((long)(p))
#define ERR_PTR(e) ((void *)(long)(e))

// ---- strings ------------------------------------------------------------------------------------
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
size_t strnlen(const char *s, size_t n);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcasecmp(const char *a, const char *b);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *h, const char *n);
size_t strlcpy(char *dst, const char *src, size_t n);
size_t strlcat(char *dst, const char *src, size_t n);
u64 strtou64(const char *s, const char **end, int base);
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int snprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

// ---- logging ------------------------------------------------------------------------------------
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void __noreturn panic(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void backtrace(u64 rbp);
size_t klog_read(char *buf, size_t n, size_t off);
extern bool klog_to_screen;
#define BUG_ON(c)                                                           \
    do {                                                                    \
        if (unlikely(c)) panic("BUG: %s at %s:%d", #c, __FILE__, __LINE__); \
    } while (0)

// ---- intrusive doubly linked list ---------------------------------------------------------------
struct list {
    struct list *next, *prev;
};

#define LIST_INIT(name) { &(name), &(name) }
static inline void list_init(struct list *l) { l->next = l->prev = l; }
static inline bool list_empty(const struct list *l) { return l->next == l; }

static inline void list_insert(struct list *n, struct list *prev, struct list *next) {
    n->prev = prev;
    n->next = next;
    prev->next = n;
    next->prev = n;
}

static inline void list_add(struct list *head, struct list *n) { list_insert(n, head, head->next); }
static inline void list_add_tail(struct list *head, struct list *n) { list_insert(n, head->prev, head); }

static inline void list_del(struct list *n) {
    n->prev->next = n->next;
    n->next->prev = n->prev;
    list_init(n);
}

#define list_entry(p, type, member)    container_of(p, type, member)
#define list_first(head, type, member) list_entry((head)->next, type, member)
#define list_last(head, type, member)  list_entry((head)->prev, type, member)
#define list_for_each(pos, head, member)                                               \
    for (pos = list_entry((head)->next, typeof(*pos), member); &pos->member != (head); \
        pos = list_entry(pos->member.next, typeof(*pos), member))
#define list_for_each_safe(pos, tmp, head, member)                \
    for (pos = list_entry((head)->next, typeof(*pos), member),    \
        tmp = list_entry(pos->member.next, typeof(*pos), member); \
        &pos->member != (head); pos = tmp, tmp = list_entry(tmp->member.next, typeof(*pos), member))

// ---- atomics (needed only for state touched outside the big kernel lock) ------------------------
#define atomic_inc(p)     __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define atomic_dec(p)     __atomic_sub_fetch((p), 1, __ATOMIC_SEQ_CST)
#define atomic_xchg(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)

// ---- boot information, copied out of bootloader memory ------------------------------------------
struct boot_module {
    u64 phys;
    u64 size;
    char name[64];
};

struct boot_info {
    char cmdline[512];
    u64 hhdm;
    u64 kernel_phys, kernel_virt;
    u64 rsdp_phys;
    s64 boot_time;
    u64 tsc_hz;
    bool uefi;
    u64 entropy[8];
    struct boot_module modules[4];
    int nmodules;
    // framebuffer
    u64 fb_phys;
    u32 fb_width, fb_height, fb_pitch, fb_bpp;
    u8 fb_rs, fb_gs, fb_bs, fb_rsz, fb_gsz, fb_bsz;
};

extern struct boot_info boot;
bool cmdline_has(const char *key);
bool cmdline_get(const char *key, char *out, size_t n);

u32 crc32c(u32 crc, const void *buf, size_t n);
void random_bytes(void *buf, size_t n);
ssize_t random_to_user(void *b, size_t n);
void random_add_entropy(u64 v);
int lz4_decompress(const u8 *src, int slen, u8 *dst, int dcap);
int lz4_compress(const u8 *src, int slen, u8 *dst, int dcap);
