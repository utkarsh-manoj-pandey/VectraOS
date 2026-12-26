// SPDX-License-Identifier: GPL-3.0-or-later
// Freestanding string routines and printf formatting.
#include "kernel.h"

void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    size_t q = n >> 3;
    n &= 7;
    asm volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(q)::"memory");
    asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n)::"memory");
    return r;
}

void *memmove(void *d, const void *s, size_t n) {
    if (d <= s || (u8 *)d >= (u8 *)s + n) return memcpy(d, s, n);
    u8 *dd = (u8 *)d + n - 1;
    const u8 *ss = (const u8 *)s + n - 1;
    asm volatile("std; rep movsb; cld" : "+D"(dd), "+S"(ss), "+c"(n)::"memory");
    return d;
}

void *memset(void *d, int c, size_t n) {
    void *r = d;
    size_t q = n >> 3;
    n &= 7;
    asm volatile("rep stosq" : "+D"(d), "+c"(q) : "a"(0x0101010101010101UL * (u8)c) : "memory");
    asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

int memcmp(const void *a, const void *b, size_t n) {
    const u8 *x = a, *y = b;
    for (; n >= 8 && *(const u64 *)x == *(const u64 *)y; n -= 8, x += 8, y += 8);
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return p - s;
}

size_t strnlen(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (u8)*a - (u8)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (u8)*a - (u8)*b;
        if (!*a) break;
    }
    return 0;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int strcasecmp(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) a++, b++;
    return lower(*a) - lower(*b);
}

char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c) {
    const char *r = NULL;
    for (;; s++) {
        if (*s == (char)c) r = s;
        if (!*s) return (char *)r;
    }
}

char *strstr(const char *h, const char *n) {
    size_t l = strlen(n);
    for (; *h; h++)
        if (!strncmp(h, n, l)) return (char *)h;
    return l ? NULL : (char *)h;
}

size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) {
        size_t c = l < n - 1 ? l : n - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return l;
}

size_t strlcat(char *d, const char *s, size_t n) {
    size_t l = strnlen(d, n);
    return l + strlcpy(d + l, s, n - l);
}

u64 strtou64(const char *s, const char **end, int base) {
    u64 v = 0;
    while (*s == ' ') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') {
        s += 2;
        base = 16;
    }
    if (base == 0) base = 10;
    for (;; s++) {
        int c = lower(*s), d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = s;
    return v;
}

int vsnprintf(char *buf, size_t n, const char *f, va_list ap) {
    size_t o = 0;
#define PUT(c)                      \
    do {                            \
        char _c = (c);              \
        if (o + 1 < n) buf[o] = _c; \
        o++;                        \
    } while (0)
    for (; *f; f++) {
        if (*f != '%') {
            PUT(*f);
            continue;
        }
        bool left = false, zero = false, plus = false, alt = false;
        for (f++;; f++) {
            if (*f == '-') left = true;
            else if (*f == '0') zero = true;
            else if (*f == '+') plus = true;
            else if (*f == '#') alt = true;
            else break;
        }
        int width = 0, prec = -1, lng = 0;
        if (*f == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = true;
                width = -width;
            }
            f++;
        } else
            while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') {
            f++;
            prec = 0;
            if (*f == '*') {
                prec = va_arg(ap, int);
                f++;
            } else
                while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0';
        }
        while (*f == 'l' || *f == 'z' || *f == 'h' || *f == 't') {
            if (*f != 'h') lng++;
            f++;
        }
        char tmp[72];
        const char *s = tmp;
        int len = 0;
        char sign = 0;
        u64 v;
        int base = 10;
        bool up = false;
        switch (*f) {
        case 'd':
        case 'i': {
            s64 x = lng ? va_arg(ap, s64) : va_arg(ap, int);
            if (x < 0) {
                sign = '-';
                v = -(u64)x;
            } else {
                v = x;
                if (plus) sign = '+';
            }
            goto num;
        }
        case 'u': v = lng ? va_arg(ap, u64) : va_arg(ap, u32); goto num;
        case 'o':
            base = 8;
            v = lng ? va_arg(ap, u64) : va_arg(ap, u32);
            goto num;
        case 'X': up = true; /* fall through */
        case 'x':
            base = 16;
            v = lng ? va_arg(ap, u64) : va_arg(ap, u32);
            goto num;
        case 'p':
            base = 16;
            v = (u64)va_arg(ap, void *);
            alt = true;
        num:
            {
                char *e = tmp + sizeof(tmp), *p = e;
                bool pfx = alt && base == 16 && v;
                do {
                    int d = v % base;
                    *--p = d < 10 ? '0' + d : (up ? 'A' : 'a') + d - 10;
                    v /= base;
                } while (v);
                while (e - p < prec) *--p = '0';
                if (zero && !left && prec < 0)
                    while (e - p < width - (sign ? 1 : 0) - (pfx ? 2 : 0) && p > tmp + 3) *--p = '0';
                if (pfx) {
                    *--p = up ? 'X' : 'x';
                    *--p = '0';
                }
                if (sign) *--p = sign;
                s = p;
                len = e - p;
                break;
            }
        case 'c':
            tmp[0] = va_arg(ap, int);
            len = 1;
            break;
        case 's':
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            len = prec >= 0 ? (int)strnlen(s, prec) : (int)strlen(s);
            break;
        case '%':
            tmp[0] = '%';
            len = 1;
            break;
        default:
            tmp[0] = '%';
            tmp[1] = *f;
            len = 2;
            if (!*f) f--;
            break;
        }
        if (!left)
            for (int i = len; i < width; i++) PUT(' ');
        for (int i = 0; i < len; i++) PUT(s[i]);
        if (left)
            for (int i = len; i < width; i++) PUT(' ');
    }
    if (n) buf[o < n ? o : n - 1] = 0;
    return o;
#undef PUT
}

int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}
