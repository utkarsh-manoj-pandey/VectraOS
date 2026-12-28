// SPDX-License-Identifier: GPL-3.0-or-later
// Tries user/lib/heap.c: blocks of all sizes in several threads, their contents, what is given back, and that damage is
// noticed.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
void *h_malloc(size_t), *h_calloc(size_t, size_t), *h_realloc(void *, size_t), *h_aligned(size_t, size_t);
void h_free(void *);
size_t h_usable(void *);
int h_trim(size_t);
void h_fork(int);

static int bad;
#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) printf("wrong: line %d: %s\n", __LINE__, #x), bad = 1; \
    } while (0)

static unsigned rnd(unsigned *s) { return *s = *s * 1664525u + 1013904223u, *s >> 7; }

static size_t some(unsigned *s) {
    unsigned k = rnd(s) % 100;
    return k < 55 ? rnd(s) % 200
        : k < 85  ? rnd(s) % 5000
        : k < 97  ? rnd(s) % 60000
        : k < 99  ? rnd(s) % 300000
                  : rnd(s) % 3000000;
}

static void *work(void *arg) {
    enum { N = 700 };
    static __thread struct {
        unsigned char *p;
        size_t n;
        unsigned char v;
    } a[N];
    unsigned s = (unsigned)(size_t)arg * 7919 + 17;
    memset(a, 0, sizeof(a));
    for (int t = 0; t < 400000 && !bad; t++) {
        int i = rnd(&s) % N;
        if (a[i].p) {
            size_t n = a[i].n;
            CHECK(!n || (a[i].p[0] == a[i].v && a[i].p[n - 1] == a[i].v && a[i].p[n / 2] == a[i].v));
            if (t % 16 == 0)
                for (size_t k = 0; k < n; k++)
                    if (a[i].p[k] != a[i].v) {
                        CHECK(!"contents");
                        break;
                    }
            if (rnd(&s) % 3 == 0) {
                size_t m = some(&s);
                unsigned char *p = h_realloc(a[i].p, m);
                CHECK(p && !((size_t)p & 15) && h_usable(p) >= m);
                size_t both = n < m ? n : m;
                CHECK(!both || (p[0] == a[i].v && p[both - 1] == a[i].v && p[both / 2] == a[i].v));
                a[i].p = p, a[i].n = m;
                memset(p, a[i].v, m);
                continue;
            }
            h_free(a[i].p);
            a[i].p = NULL;
            continue;
        }
        size_t n = a[i].n = some(&s);
        int k = rnd(&s) % 8;
        a[i].v = rnd(&s);
        if (k == 0) {
            a[i].p = h_calloc(1, n);
            for (size_t j = 0; j < n; j++)
                if (a[i].p[j]) {
                    CHECK(!"calloc");
                    break;
                }
        } else if (k == 1) {
            size_t al = 16ul << rnd(&s) % 10;
            a[i].p = h_aligned(al, n);
            CHECK(!((size_t)a[i].p & (al - 1)));
        } else a[i].p = h_malloc(n);
        CHECK(a[i].p && !((size_t)a[i].p & 15) && h_usable(a[i].p) >= n);
        memset(a[i].p, a[i].v, n);
    }
    for (int i = 0; i < N; i++) h_free(a[i].p);
    return NULL;
}

static long held(void) {  // kB of own memory
    FILE *f = fopen("/proc/self/statm", "r");
    long a = 0, b = 0, c = 0;
    if (f) fscanf(f, "%ld %ld %ld", &a, &b, &c), fclose(f);
    return (b - c) * 4;
}

static int stopped(void (*f)(void)) {  // does the program end with an error?
    int p = fork(), st = 0;
    if (!p) {
        close(2);
        f();
        _exit(0);
    }
    waitpid(p, &st, 0);
    return WIFSIGNALED(st);
}

static void twice(void) {
    char *p = h_malloc(100);
    h_free(p), h_free(p);
}
static void beyond(void) {
    char *p = h_malloc(100), *q = h_malloc(100);
    memset(p, 1, 130), h_free(p), h_free(q);
}
static void other(void) {
    char *p = h_malloc(1000);
    h_free(p + 64);
}

int main(void) {
    pthread_t t[4];
    struct timespec a, b;
    for (size_t i = 0; i < 4; i++) pthread_create(&t[i], NULL, work, (void *)i);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    h_trim(0);
    long k = held();
    printf("after 1.6 million steps of 4 threads: %ld kB held\n", k);
    CHECK(k < 3000);
    CHECK(stopped(twice) && stopped(beyond) && stopped(other));
    CHECK(!h_malloc((size_t)-1) && !h_calloc((size_t)1 << 40, (size_t)1 << 40));
    // many small ones, every second freed, used again
    enum { N = 100000 };
    static char *p[N];
    memset(p, 1, sizeof(p));
    long before = held();
    for (int i = 0; i < N; i++) p[i] = h_malloc(40);
    long full = held() - before;
    printf("100000 times 40 bytes: %ld kB\n", full);
    CHECK(full < 5000);
    for (int i = 0; i < N; i++) h_free(p[i]);
    h_trim(0);
    printf("given back: %ld kB left\n", held() - before);
    CHECK(held() - before < 100);
    // strings that grow
    char *q = NULL;
    for (int i = 1; i < 200000; i++) q = h_realloc(q, i), q[i - 1] = i;
    int ok = 1;
    for (int i = 1; i < 200000; i++) ok &= q[i - 1] == (char)i;
    CHECK(ok);
    h_free(q);
    // empty memory again after use
    for (int i = 0; i < 200; i++) {
        size_t n = 1000 + i * 700;
        char *x = h_malloc(n);
        memset(x, 255, n), h_free(x);
        if (i & 1) h_trim(0);
        x = h_calloc(n, 1);
        for (size_t j = 0; j < n; j++)
            if (x[j]) {
                CHECK(!"calloc after use");
                break;
            }
        h_free(x);
    }
    h_fork(-1), h_fork(0);
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int r = 0; r < 100; r++) {
        for (int i = 0; i < 10000; i++) p[i] = h_malloc(16 + i % 500);
        for (int i = 0; i < 10000; i++) h_free(p[(i * 7) % 10000]);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%.0f ns for a malloc and a free\n", ((b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec) / 1e6);
    puts(bad ? "FAILED" : "heap ok");
    return bad;
}
