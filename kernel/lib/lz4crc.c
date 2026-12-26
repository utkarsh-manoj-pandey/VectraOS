// SPDX-License-Identifier: GPL-3.0-or-later
// LZ4 block codec (used for compressed RAM and VecFS clusters) and CRC-32C.
#include "x86.h"

static u32 crc_table[256];

u32 crc32c(u32 crc, const void *buf, size_t n) {
    const u8 *p = buf;
    crc = ~crc;
    if (cpu_feat.sse42) {
        u64 c = crc;
        for (; n >= 8; n -= 8, p += 8) asm("crc32q %1,%0" : "+r"(c) : "rm"(*(const u64 *)p));
        crc = c;
        for (; n; n--, p++) asm("crc32b %1,%0" : "+r"(crc) : "rm"(*p));
        return ~crc;
    }
    if (!crc_table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0x82F63B78 : c >> 1;
            crc_table[i] = c;
        }
    while (n--) crc = (crc >> 8) ^ crc_table[(crc ^ *p++) & 0xff];
    return ~crc;
}

// Returns the decompressed size, or -1 if the input is malformed or would overflow dst.
int lz4_decompress(const u8 *s, int slen, u8 *dst, int dcap) {
    const u8 *end = s + slen;
    u8 *d = dst, *dend = dst + dcap;
    while (s < end) {
        u32 tok = *s++, len = tok >> 4;
        if (len == 15) {
            u8 b;
            do {
                if (s >= end) return -1;
                b = *s++;
                len += b;
            } while (b == 255);
        }
        if (len > (u64)(end - s) || len > (u64)(dend - d)) return -1;
        if (len <= 16 && end - s >= 16 && dend - d >= 16) {
            ((u64 *)d)[0] = ((const u64 *)s)[0];
            ((u64 *)d)[1] = ((const u64 *)s)[1];
        } else memcpy(d, s, len);
        d += len;
        s += len;
        if (s >= end) break;
        if (end - s < 2) return -1;
        u32 off = s[0] | s[1] << 8;
        s += 2;
        if (!off || off > (u64)(d - dst)) return -1;
        len = tok & 15;
        if (len == 15) {
            u8 b;
            do {
                if (s >= end) return -1;
                b = *s++;
                len += b;
            } while (b == 255);
        }
        len += 4;
        if (len > (u64)(dend - d)) return -1;
        const u8 *m = d - off;
        if (off >= 8 && (u64)(dend - d) >= len + 8) {
            u8 *e = d + len;
            do {
                *(u64 *)d = *(const u64 *)m;
                d += 8;
                m += 8;
            } while (d < e);
            d = e;
        } else {
            while (len--) *d++ = *m++;
        }
    }
    return d - dst;
}

// Fast greedy compressor. Returns the compressed size, or 0 if it does not fit in dcap.
int lz4_compress(const u8 *src, int slen, u8 *dst, int dcap) {
    static u16 table[4096];  // callers hold the BKL and never sleep in here
    memset(table, 0, sizeof(table));
    const u8 *ip = src, *anchor = src, *end = src + slen, *mflimit = end - 12;
    u8 *op = dst, *oend = dst + dcap;
#define EMIT_LEN(l)                   \
    do {                              \
        u32 _l = (l);                 \
        while (_l >= 255) {           \
            if (op >= oend) return 0; \
            *op++ = 255;              \
            _l -= 255;                \
        }                             \
        if (op >= oend) return 0;     \
        *op++ = _l;                   \
    } while (0)
    if (slen > 65536) return 0;  // match offsets are 16 bits
    if (slen > 13) {
        ip++;
        int miss = 0;
        while (ip < mflimit) {
            u32 seq = *(const u32 *)ip, h = (seq * 2654435761u) >> 20;
            const u8 *ref = src + table[h];
            table[h] = ip - src;
            if (ref >= ip || *(const u32 *)ref != seq) {
                ip += 1 + (miss++ >> 5);
                continue;
            }
            miss = 0;
            while (ip > anchor && ref > src && ip[-1] == ref[-1]) ip--, ref--;
            u32 lit = ip - anchor, ml = 4;
            while (ip + ml < end - 5 && ip[ml] == ref[ml]) ml++;
            if (op + lit + 8 > oend) return 0;
            u8 *tok = op++;
            *tok = (lit >= 15 ? 15 : lit) << 4 | (ml - 4 >= 15 ? 15 : ml - 4);
            if (lit >= 15) EMIT_LEN(lit - 15);
            if (op + lit + 2 > oend) return 0;
            memcpy(op, anchor, lit);
            op += lit;
            u32 off = ip - ref;
            *op++ = off;
            *op++ = off >> 8;
            if (ml - 4 >= 15) EMIT_LEN(ml - 4 - 15);
            ip += ml;
            anchor = ip;
        }
    }
    u32 lit = end - anchor;
    if (op + lit + 2 + lit / 255 > oend) return 0;
    *op++ = (lit >= 15 ? 15 : lit) << 4;
    if (lit >= 15) EMIT_LEN(lit - 15);
    if (op + lit > oend) return 0;
    memcpy(op, anchor, lit);
    return op + lit - dst;
#undef EMIT_LEN
}
