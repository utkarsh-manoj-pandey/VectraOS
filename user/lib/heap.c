// SPDX-License-Identifier: GPL-3.0-or-later
// The memory of our programs: malloc and its relatives in place of musl's, which keeps blocks of one size together and
// so holds much more than small programs need. Here a block costs 8 bytes more than was asked for, free neighbours
// become one, the best fitting place is taken, and pages that nobody uses go back to the system. Every block carries a
// check value: a program that wrote past the end of its memory or gave something back twice is stopped, it does not go
// on with broken data.
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef HEAP_TEST  // tests/heap.c has the one of the system next to this one
#define malloc             h_malloc
#define free               h_free
#define calloc             h_calloc
#define realloc            h_realloc
#define aligned_alloc      h_aligned
#define malloc_usable_size h_usable
#define malloc_trim        h_trim
#define __fork_handler     h_fork
#endif

typedef uint64_t u64;
enum { PAGE = 4096, LEAST = 32, TRACKED = 8192, BIG = 256 << 10, SEGMENT = 1 << 20, IDLE = 96 << 10, MUCH = 768 << 10 };
enum { USED = 1, BEFORE = 2, OWN = 4, FLAGS = 15 };  // BEFORE: the block in front is used. OWN: a mapping of its own

struct block {
    u64 before;                 // size of the block in front; belongs to that block while it is used
    u64 head;                   // size and flags, the upper 16 bits check them
    struct block *next, *prev;  // of free ones, from here on the memory of the program
    u64 dirty;                  // free ones from TRACKED on: bytes that the system has not got back
};

#define UP(x, a)   (((u64)(x) + (a) - 1) & ~((u64)(a) - 1))
#define DOWN(x, a) ((u64)(x) & ~((u64)(a) - 1))
#define SIZE(h)    ((h) & ~(u64)FLAGS)

static struct {
    struct block *next, *prev;
} bins[192];
static u64 map[3], secret, idle, used, last;
static int busy;  // 0 free, 1 taken, 2 taken and somebody waits

static void lock(void) {
    for (int i = 0, z = 0; i < 64; i++, z = 0) {
        if (!__atomic_load_n(&busy, __ATOMIC_RELAXED) &&
            __atomic_compare_exchange_n(&busy, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        __builtin_ia32_pause();
    }
    int e = errno;
    while (__atomic_exchange_n(&busy, 2, __ATOMIC_ACQUIRE))
        syscall(SYS_futex, &busy, 128, 2, NULL);  // FUTEX_WAIT_PRIVATE
    errno = e;
}

static void unlock(void) {
    if (__atomic_exchange_n(&busy, 0, __ATOMIC_RELEASE) == 2) syscall(SYS_futex, &busy, 129, 1);  // FUTEX_WAKE_PRIVATE
}

void __fork_handler(int who) {  // called by musl's fork: before it, then in the parent (0) and in the child (1)
    if (who < 0) lock();
    else if (who) busy = 0;
    else unlock();
}

static _Noreturn void damaged(void) {
    static const char s[] =
        "the memory of this program is damaged: something wrote past the end of a block, or it was freed twice\n";
    write(2, s, sizeof(s) - 1);
    abort();
}

static inline struct block *at(const struct block *p, u64 off) { return (struct block *)((char *)p + off); }
static inline u64 seal(const struct block *p, u64 v) {
    return ((((u64)p ^ secret ^ v) * 0x9E3779B97F4A7C15ull) & 0xFFFFull << 48) | v;
}
static inline void set(struct block *p, u64 v) { __atomic_store_n(&p->head, seal(p, v), __ATOMIC_RELAXED); }
static inline u64 head(const struct block *p) {
    u64 h = __atomic_load_n(&p->head, __ATOMIC_RELAXED), v = h & ((1ull << 48) - 1);
    if (__builtin_expect(seal(p, v) != h, 0)) damaged();
    return v;
}

static int bin_of(u64 n) {  // exact below 1 kB, then four for each power of two
    if (n < 1024) return n >> 4;
    int k = 63 - __builtin_clzll(n);
    return 64 + (k - 10) * 4 + (n >> (k - 2) & 3);
}

static inline u64 dirt(const struct block *p, u64 n) { return n >= TRACKED ? p->dirty : n; }

static void insert(struct block *p, u64 n, u64 d) {  // free, n bytes; the flag of the one behind is set by the caller
    int b = bin_of(n);
    struct block *h = (struct block *)((char *)&bins[b] - offsetof(struct block, next));
    p->next = bins[b].next, p->prev = h;
    p->next->prev = p, bins[b].next = p;
    map[b >> 6] |= 1ull << (b & 63);
    if (n >= TRACKED) p->dirty = d < n ? d : n, idle += p->dirty;
}

static void take_out(struct block *p, u64 n) {
    int b = bin_of(n);
    if (p->next->prev != p || p->prev->next != p) damaged();
    p->next->prev = p->prev, p->prev->next = p->next;
    if (bins[b].next == bins[b].prev && (char *)bins[b].next == (char *)&bins[b] - offsetof(struct block, next))
        map[b >> 6] &= ~(1ull << (b & 63));
    if (n >= TRACKED) idle -= p->dirty;
}

static bool more(u64 n) {
    u64 z = UP(n + 64, SEGMENT);
    if (!secret) {
        for (int i = 0; i < 192; i++)
            bins[i].next = bins[i].prev = (struct block *)((char *)&bins[i] - offsetof(struct block, next));
        if (getrandom(&secret, sizeof(secret), GRND_NONBLOCK) != sizeof(secret))
            secret = (u64)&z ^ __builtin_ia32_rdtsc();
        secret |= 1;
    }
    struct block *p = mmap(NULL, z, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
    set(p, (z - 16) | BEFORE);
    struct block *e = at(p, z - 16);
    e->before = z - 16;
    set(e, USED);  // the end: size 0
    insert(p, z - 16, 0);
    return true;
}

static struct block *find(u64 n) {
    int b = bin_of(n);
    if (b >= 64) {  // blocks of several sizes: the best of some
        struct block *h = (struct block *)((char *)&bins[b] - offsetof(struct block, next)), *best = NULL;
        u64 k = ~0ull;
        int left = 24;
        for (struct block *q = h->next; q != h && q && left--; q = q->next) {
            u64 z = SIZE(head(q));
            if (z >= n && z < k) best = q, k = z;
            if (z == n) break;
        }
        if (best) return best;
        b++;
    }
    for (int w = b >> 6; w < 3; w++) {
        u64 m = map[w];
        if (w == b >> 6) m &= ~0ull << (b & 63);
        if (m) return bins[w * 64 + __builtin_ctzll(m)].next;
    }
    return NULL;
}

static void give(struct block *p) {  // p is used
    u64 h = head(p), n = SIZE(h), d = n;
    struct block *q = at(p, n);
    used -= n;
    u64 hq = head(q);
    if (!(hq & USED)) {
        u64 m = SIZE(hq);
        d += dirt(q, m);
        take_out(q, m);
        n += m;
    }
    if (!(h & BEFORE)) {
        u64 m = p->before;
        struct block *r = at(p, -m);
        u64 hr = head(r);
        if (hr & USED || SIZE(hr) != m) damaged();
        d += dirt(r, m);
        take_out(r, m);
        n += m, p = r;
    }
    set(p, n | BEFORE);
    q = at(p, n);
    q->before = n;
    set(q, head(q) & ~(u64)BEFORE);
    insert(p, n, d);
}

static void release(void) {  // the pages inside of free blocks go back
    int e = errno;
    for (int b = bin_of(TRACKED); b < 192; b++) {
        struct block *h = (struct block *)((char *)&bins[b] - offsetof(struct block, next));
        for (struct block *q = h->next; q != h; q = q->next) {
            if (q->dirty < PAGE) continue;
            u64 a = UP((char *)q + sizeof(*q), PAGE), z = DOWN((char *)q + SIZE(head(q)), PAGE);
            if (z > a && madvise((void *)a, z - a, MADV_DONTNEED)) continue;
            idle -= q->dirty, q->dirty = 0;
        }
    }
    errno = e;
}

// p is free and gets used with n bytes; the rest stays free. zero: from where to where the memory is known to be empty
static void carve(struct block *p, u64 n, u64 *zero) {
    u64 h = head(p), all = SIZE(h), d = dirt(p, all);
    take_out(p, all);
    if (zero && all >= TRACKED && !d) zero[0] = UP((char *)p + sizeof(*p), PAGE), zero[1] = DOWN((char *)p + all, PAGE);
    if (all - n >= LEAST) {
        struct block *r = at(p, n), *q = at(p, all);
        set(r, (all - n) | BEFORE);
        q->before = all - n;
        insert(r, all - n, d);
        all = n;
    } else {
        struct block *q = at(p, all);
        set(q, head(q) | BEFORE);
    }
    set(p, all | (h & BEFORE) | USED);
    used += all;
}

static void *own(size_t n) {
    u64 z = UP(n + 16, PAGE);
    if (!secret) {
        lock();
        if (!secret) more(1);
        unlock();
    }
    struct block *p = mmap(NULL, z, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    set(p, z | USED | OWN);
    return (char *)p + 16;
}

static inline u64 need(size_t n) { return n + 8 <= LEAST ? LEAST : UP(n + 8, 16); }

static void *get(size_t n, u64 *zero) {
    if (n > PTRDIFF_MAX - 4 * PAGE) return errno = ENOMEM, NULL;
    if (n >= BIG) return own(n);
    u64 k = need(n);
    lock();
    struct block *p = find(k);
    if (!p && more(k)) p = find(k);
    if (p) carve(p, k, zero);
    unlock();
    if (!p) return errno = ENOMEM, NULL;
    return (char *)p + 16;
}

void *malloc(size_t n) { return get(n, NULL); }

void *calloc(size_t m, size_t n) {
    u64 z[2] = { 0 };
    if (__builtin_mul_overflow(m, n, &n)) return errno = ENOMEM, NULL;
    char *p = get(n, z);
    if (!p || n >= BIG) return p;
    u64 a = (u64)p, e = a + n;
    if (z[1] <= z[0] || z[0] >= e || z[1] <= a) return memset(p, 0, n);
    if (z[0] > a) memset(p, 0, z[0] - a);
    if (z[1] < e) memset((char *)z[1], 0, e - z[1]);
    return p;
}

static struct block *mine(void *q) {
    struct block *p = (struct block *)((char *)q - 16);
    if ((u64)q & 15 || !(head(p) & USED)) damaged();
    return p;
}

void free(void *q) {
    if (!q) return;
    struct block *p = mine(q);
    u64 h = head(p);
    if (h & OWN) {
        int e = errno;
        munmap((char *)p - p->before, p->before + SIZE(h));
        errno = e;
        return;
    }
    lock();
    give(p);
    // not again and again while a program works: every page that comes back costs time
    if (idle > IDLE && idle > used / 16 && (idle > MUCH + used / 8 || __builtin_ia32_rdtsc() - last > 40000000))
        release(), last = __builtin_ia32_rdtsc();
    unlock();
}

int malloc_trim(size_t keep) {  // for programs that are going to wait for a while
    lock();
    bool some = idle > keep;
    if (some) release();
    unlock();
    return some;
}

void *realloc(void *q, size_t n) {
    if (!q) return malloc(n);
    if (n > PTRDIFF_MAX - 4 * PAGE) return errno = ENOMEM, NULL;
    struct block *p = mine(q);
    u64 h = head(p), have = SIZE(h), room = h & OWN ? have - 16 : have - 8;
    if (h & OWN) {
        u64 z = UP(n + 16, PAGE);
        if (z == have || (n <= room && n >= room / 2 && have - z < BIG)) return q;
        if (n >= BIG / 2 && !p->before) {
            struct block *t = mremap(p, have, z, MREMAP_MAYMOVE);
            if (t == MAP_FAILED) return n <= room ? q : NULL;
            set(t, z | USED | OWN);
            return (char *)t + 16;
        }
    } else if (n < BIG) {
        u64 k = need(n);
        lock();
        h = head(p);
        struct block *b = at(p, have);
        u64 hb = head(b), d = have, with = have + (hb & USED ? 0 : SIZE(hb));
        if (k <= with && (k > have || have - k >= LEAST)) {
            if (with > have) d = dirt(b, SIZE(hb)), take_out(b, SIZE(hb));
            if (k < have) d = with > have ? d + (have - k) : have - k;
            u64 all = with - k >= LEAST ? k : with;
            struct block *e = at(p, with);
            if (all < with) {
                struct block *r = at(p, all);
                set(r, (with - all) | BEFORE);
                e->before = with - all;
                set(e, head(e) & ~(u64)BEFORE);
                insert(r, with - all, d);
            } else set(e, head(e) | BEFORE);
            set(p, all | (h & BEFORE) | USED);
            used += all - have;
            have = all;
        }
        unlock();
        if (k <= have) return q;
    }
    void *t = malloc(n);
    if (!t) return n <= room ? q : NULL;
    memcpy(t, q, n < room ? n : room);
    free(q);
    return t;
}

void *aligned_alloc(size_t al, size_t n) {
    if (!al || al & (al - 1)) return errno = EINVAL, NULL;
    if (al <= 16) return malloc(n);
    if (n > PTRDIFF_MAX - al - 4 * PAGE) return errno = ENOMEM, NULL;
    char *q = malloc(n + al + LEAST);
    if (!q || !((u64)q & (al - 1))) return q;
    char *a = (char *)UP(q + LEAST, al);
    struct block *p = mine(q), *t = (struct block *)(a - 16);
    u64 h = head(p), front = (char *)t - (char *)p;
    if (h & OWN) {
        t->before = front;
        set(t, (SIZE(h) - front) | USED | OWN);
        return a;
    }
    lock();
    h = head(p);
    set(t, (SIZE(h) - front) | USED | BEFORE);
    set(p, front | (h & BEFORE) | USED);
    give(p);
    unlock();
    return a;
}

size_t malloc_usable_size(void *q) {
    if (!q) return 0;
    u64 h = head(mine(q));
    return SIZE(h) - (h & OWN ? 16 : 8);
}
