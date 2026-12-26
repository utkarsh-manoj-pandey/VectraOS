// SPDX-License-Identifier: GPL-3.0-or-later
// Links the kernel's own crypto objects into a host program. Reads one request per line, prints the result as hex.
#include "../kernel/include/x86.h"  // the kernel declares its own string functions, so the libc headers for them stay out
#include "../kernel/include/crypto.h"
#include <stdio.h>
void *malloc(size_t n);
void free(void *p);
struct cpu_features cpu_feat;
void *vmalloc(size_t n) { return malloc(n); }
void vfree(void *p) { free(p); }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
void kernel_fpu_begin(void) {}
void kernel_fpu_end(void) {}
void yield(void) {}

static size_t hex(char *s, uint8_t *o) {
    size_t n = 0;
    if (*s == '-') return 0;
    while (s[0] && s[1]) {
        sscanf(s, "%2hhx", &o[n++]);
        s += 2;
    }
    return n;
}

static void out(const uint8_t *p, size_t n) {
    while (n--) printf("%02x", *p++);
    putchar('\n');
    fflush(stdout);
}

int main(void) {
    static char l[1 << 20], a[1 << 19], b[1 << 19], c[1 << 10];
    static uint8_t x[1 << 18], y[1 << 18], z[1 << 18];
    unsigned p, q, r;
    while (fgets(l, sizeof(l), stdin)) {
        if (sscanf(l, "chacha %s %u %s", a, &p, b) == 3) {
            hex(a, x);
            hex(b, y);
            uint64_t n;
            memcpy(&n, y, 8);
            chacha20_block((uint32_t *)x, p, n, z);
            out(z, 64);
        } else if (sscanf(l, "sha256 %s", a) == 1) {
            size_t n = hex(a, x);
            sha256(x, n, z);
            out(z, 32);
        } else if (sscanf(l, "blake2b %u %s %s", &p, a, b) == 3) {
            size_t n = hex(a, x), k = hex(b, y);
            blake2b(z, p, x, n, y, k);
            out(z, p);
        } else if (sscanf(l, "argon2id %s %s %u %u %u", a, b, &p, &q, &r) == 5) {
            size_t n = hex(a, x), k = hex(b, y);
            argon2id(x, n, y, k, p, q, z, r);
            out(z, r);
        } else if (sscanf(l, "xts %u %s %s %u %s", &p, c, a, &q, b) == 5) {
            cpu_feat.aesni = p;
            struct aes_xts k __attribute__((aligned(16)));
            hex(a, x);
            aes_xts_init(&k, x);
            size_t n = hex(b, y);
            aes_xts_crypt(&k, q, y, z, n, c[0] == 'e');
            out(z, n);
        } else puts("?");
    }
    return 0;
}
