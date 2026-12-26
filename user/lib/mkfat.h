// SPDX-License-Identifier: GPL-3.0-or-later
// Makes FAT16 and FAT32 file systems and writes to disks. Used by the installer (vinstall) and by vdisk.
#pragma once
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>
#include "vx.h"

enum { MIB = 1 << 20 };

static void put16(u8 *p, u32 v) {
    p[0] = v;
    p[1] = v >> 8;
}

static void put32(u8 *p, u32 v) {
    put16(p, v);
    put16(p + 2, v >> 16);
}

static inline void put64(u8 *p, u64 v) {
    put32(p, v);
    put32(p + 4, v >> 32);
}

static int write_at(int f, const void *b, size_t n, u64 at) {
    for (size_t o = 0; o < n;) {
        ssize_t w = pwrite(f, (const char *)b + o, n - o, at + o);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) {
            if (!w) errno = EIO;
            return -1;
        }
        o += w;
    }
    return 0;
}

static int zero(int f, u64 at, u64 n) {
    static u8 z[MIB];
    while (n) {
        size_t k = MIN(n, (u64)MIB);
        if (write_at(f, z, k, at)) return -1;
        at += k;
        n -= k;
    }
    return 0;
}

// `sectors` sectors of `ss` bytes from byte `at` of the file f become an empty FAT file system. hidden: sectors in
// front of the partition.
static int fat_make(int f, u64 at, u64 sectors, u32 ss, u32 hidden, const char *label) {
    u64 total = MIN(sectors, 0xFFFFFFFFull), bytes = total * ss;
    int small = bytes < 66 * MIB, spc = 1, res = small ? 1 : 32, roots = small ? 512 : 0;
    u32 cl = small              ? 0
        : bytes <= 260ull * MIB ? 1024
        : bytes <= 8ull << 30   ? 4096
        : bytes <= 16ull << 30  ? 8192
        : bytes <= 32ull << 30  ? 16384
                                : 32768;
    if (small) {
        while (total / spc > 65000) spc *= 2;
        if (total / spc < 4200) {
            errno = ENOSPC;
            return -1;
        }
    } else
        while ((u32)spc * ss < cl) spc *= 2;
    u32 rootsec = (roots * 32 + ss - 1) / ss, fat = 1;
    for (int i = 0; i < 40; i++) {  // the table has to hold what is left after the table
        u64 c = (total - res - rootsec - 2ull * fat) / spc;
        u32 need = (c + 2) * (small ? 2 : 4) / ss + 1;
        if (need <= fat) break;
        fat = need;
    }
    char lb[12];
    u32 id;
    u8 s[4096] = { 0 };
    snprintf(lb, sizeof(lb), "%-11.11s", label);
    for (char *p = lb; *p; p++) *p = isalnum((u8)*p) || *p == ' ' || *p == '-' || *p == '_' ? toupper((u8)*p) : '_';
    getrandom(&id, 4, 0);
    memcpy(s, "\xEB\x58\x90VECTRAOS", 11);
    put16(s + 11, ss);
    s[13] = spc;
    put16(s + 14, res);
    s[16] = 2;
    put16(s + 17, roots);
    if (small && total < 65536) put16(s + 19, total);
    else put32(s + 32, total);
    s[21] = 0xF8;
    put16(s + 22, small ? fat : 0);
    put16(s + 24, 63);
    put16(s + 26, 255);
    put32(s + 28, hidden);
    u8 *x = s + (small ? 36 : 64);
    if (!small) {
        put32(s + 36, fat);
        put32(s + 44, 2);
        put16(s + 48, 1);
        put16(s + 50, 6);
    }
    x[0] = 0x80;
    x[2] = 0x29;
    put32(x + 3, id);
    memcpy(x + 7, lb, 11);
    memcpy(x + 18, small ? "FAT16   " : "FAT32   ", 8);
    memcpy(x + 26, "\xF4\xEB\xFD", 3);
    s[510] = 0x55;
    s[511] = 0xAA;
    u64 fatat = at + (u64)res * ss, data = fatat + 2ull * fat * ss;
    int r = zero(f, at, data - at + rootsec * (u64)ss + (small ? 0 : (u64)spc * ss)) || write_at(f, s, ss, at);
    if (!small) {
        u8 i[4096] = { 0 };
        memcpy(i, "RRaA", 4);
        memcpy(i + 484, "rrAa", 4);
        put32(i + 488, 0xFFFFFFFF);
        put32(i + 492, 3);
        i[510] = 0x55;
        i[511] = 0xAA;
        r |= write_at(f, i, ss, at + ss) || write_at(f, s, ss, at + 6 * ss) || write_at(f, i, ss, at + 7 * ss);
    }
    u8 t[12];
    if (small) {
        put16(t, 0xFFF8);
        put16(t + 2, 0xFFFF);
    } else {
        put32(t, 0x0FFFFFF8);
        put32(t + 4, 0x0FFFFFFF);
        put32(t + 8, 0x0FFFFFFF);
    }
    for (int k = 0; k < 2; k++) r |= write_at(f, t, small ? 4 : 12, fatat + (u64)k * fat * ss);
    u8 v[32] = { 0 };
    // the label is also the first entry of the main folder
    memcpy(v, lb, 11);
    v[11] = 8;
    r |= write_at(f, v, 32, data);
    r |= fsync(f);
    return r ? -1 : 0;
}
