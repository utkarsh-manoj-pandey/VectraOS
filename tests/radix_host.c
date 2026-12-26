// SPDX-License-Identifier: GPL-3.0-or-later
// The page tree of the kernel (kernel/lib/radix.c) against a plain table: radix_host [SEED] [STEPS]. Allocations fail
// now and then, and some of them take entries out of the tree, as the kernel does when it looks for memory.
#include "../kernel/lib/radix.c"
#include <stdio.h>
void *calloc(size_t n, size_t m);
void free(void *p);
unsigned long long strtoull(const char *s, char **e, int base);
void exit(int code);

static struct {
    u64 idx;
    void *v;
} ref[600];

static struct radix tree;
static int nref, live, failing, taking;
static u64 seed;

static u64 rnd(u64 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return n ? (seed * 0x2545F4914F6CDD1Dull >> 11) % n : 0;
}

static void fail(const char *what, u64 idx) {
    printf("WRONG: %s at %#lx with %d entries\n", what, (unsigned long)idx, nref);
    exit(1);
}

static int find(u64 idx) {
    for (int i = 0; i < nref; i++)
        if (ref[i].idx == idx) return i;
    return -1;
}

static void take(u64 idx) {
    int k = find(idx);
    radix_set(&tree, idx, NULL);
    if (k >= 0) ref[k] = ref[--nref];
}

void *kzalloc(size_t n) {
    if (failing && !rnd(6)) return NULL;
    if (taking && nref && !rnd(3))
        for (int k = 1 + rnd(4); k-- && nref;) take(ref[rnd(nref)].idx);
    live++;
    return calloc(1, n);
}

void kfree(void *p) {
    if (p) live--;
    free(p);
}

static u64 any_index(void) {
    u64 near = nref ? ref[rnd(nref)].idx : 0;
    switch (rnd(6)) {
    case 0: return rnd(100);
    case 1: return rnd(5000);
    case 2: return near + rnd(130) - 65;
    case 3: return (near & ~63ull) + rnd(2) * 64 - rnd(2);
    case 4: return 1ull << rnd(64);
    default: return rnd(0) + (rnd(1ull << 40) << rnd(24)) >> rnd(50);
    }
}

static void look(u64 from) {
    u64 idx = from, best = ~0ull;
    void *v = NULL, *got = radix_next(&tree, &idx);
    for (int i = 0; i < nref; i++)
        if (ref[i].idx >= from && ref[i].idx <= best) best = ref[i].idx, v = ref[i].v;
    if (got != v) fail("the next entry", from);
    if (got && idx != best) fail("the index of the next entry", from);
}

int main(int argc, char **argv) {
    seed = (argc > 1 ? strtoull(argv[1], NULL, 10) : 1) * 0x9E3779B97F4A7C15ull | 1;
    long steps = argc > 2 ? strtoull(argv[2], NULL, 10) : 300000;
    for (long s = 1; s <= steps; s++) {
        u64 idx = any_index();
        int limit = s / 4096 % 2 ? 60 : 600;  // sometimes nearly empty
        switch (rnd(5)) {
        case 0:
        case 1:
            if (nref >= limit) {
                take(ref[rnd(nref)].idx);
                break;
            }
            failing = !rnd(8);
            taking = !rnd(4);
            int e = radix_set(&tree, idx, (void *)s), k = find(idx);
            failing = taking = 0;
            if (e) break;
            if (k < 0) ref[k = nref++].idx = idx;
            ref[k].v = (void *)s;
            break;
        case 2: take(nref && rnd(2) ? ref[rnd(nref)].idx : idx); break;
        case 3: {
            int at = find(idx);
            if (radix_get(&tree, idx) != (at < 0 ? NULL : ref[at].v)) fail("the entry", idx);
            break;
        }
        default: look(idx);
        }
        if (tree.count != (u64)nref) fail("the number of entries", idx);
        if (s % 5000 == 0) {  // walk over all of them, as writing back does
            int n = 0;
            for (u64 at = 0; radix_next(&tree, &at);) {
                if (find(at) < 0) fail("an entry that does not exist", at);
                n++;
                if (!++at) break;  // that was the last index there is
            }
            if (n != nref) fail("a walk over all entries", n);
        }
    }
    while (nref) take(ref[0].idx);
    if (live || tree.root || tree.height) fail("memory left behind", live);
    printf("page tree: %ld steps, all the same\n", steps);
    return 0;
}
