// SPDX-License-Identifier: GPL-3.0-or-later
// Writes sound: WAV as it is, FLAC without loss at about half the size (fixed predictors, Rice codes).
#include "media.h"

enum { BLOCK = 4096 };

struct sndout {
    FILE *f;
    bool flac, bad;
    int ch, fill;
    u64 frames;
    i16 in[BLOCK * 2];
    // FLAC: one packed block
    u8 out[BLOCK * 5 + 64];
    u32 acc;
    int nacc, n;
    u32 number;
};

static void bits(struct sndout *s, u32 v, int n) {
    while (n > 0) {
        int k = MIN(n, 8 - s->nacc);
        s->acc = s->acc << k | (v >> (n - k) & ((1u << k) - 1));
        s->nacc += k;
        n -= k;
        if (s->nacc == 8) {
            if (s->n < (int)sizeof(s->out)) s->out[s->n++] = s->acc;
            s->nacc = 0;
            s->acc = 0;
        }
    }
}

static void wav_head(struct sndout *s) {
    u32 data = (u32)MIN(s->frames * s->ch * 2, 0xFFFFFF00ull), rate = RATE, bps = RATE * s->ch * 2;
    u8 h[44] = "RIFF....WAVEfmt ";
#define P4(o, v) \
    (h[o] = (v) & 255, h[(o) + 1] = (v) >> 8 & 255, h[(o) + 2] = (v) >> 16 & 255, h[(o) + 3] = (v) >> 24 & 255)
    P4(4, data + 36);
    P4(16, 16u);
    h[20] = 1;
    h[22] = s->ch;
    P4(24, rate);
    P4(28, bps);
    h[32] = s->ch * 2;
    h[34] = 16;
    memcpy(h + 36, "data", 4);
    P4(40, data);
#undef P4
    fwrite(h, 1, 44, s->f);
}

static void flac_head(struct sndout *s) {
    s->n = s->nacc = 0;
    memcpy(s->out, "fLaC", 4);
    s->n = 4;
    bits(s, 0x80, 8);  // the only block, STREAMINFO
    bits(s, 34, 24);
    bits(s, BLOCK, 16);
    bits(s, BLOCK, 16);
    bits(s, 0, 24);
    bits(s, 0, 24);
    bits(s, RATE, 20);
    bits(s, s->ch - 1, 3);
    bits(s, 15, 5);
    bits(s, s->frames >> 32 & 15, 4);
    bits(s, (u32)s->frames, 32);
    for (int i = 0; i < 16; i++) bits(s, 0, 8);
    fwrite(s->out, 1, s->n, s->f);
}

static u32 zig(i32 v) { return (u32)v << 1 ^ (u32)(v >> 31); }  // small numbers without a sign

static int rice_best(const i32 *r, int n, u64 *cost) {  // parameter and size for one stretch of the rest
    u64 sum = 0;
    for (int i = 0; i < n; i++) sum += zig(r[i]);
    int k = 0;
    while (k < 14 && (u64)n << (k + 1) < sum + n) k++;
    u64 best = ~0ull;
    int bk = 0;
    for (int j = MAX(k - 1, 0); j <= MIN(k + 1, 14); j++) {
        u64 c = (u64)n * (j + 1);
        for (int i = 0; i < n; i++) c += zig(r[i]) >> j;
        if (c < best) best = c, bk = j;
    }
    *cost += best + 4;
    return bk;
}

static void subframe(struct sndout *s, const i32 *x, int n) {
    static _Thread_local i32 r[5][BLOCK];
    bool same = true;
    for (int i = 1; i < n && same; i++) same = x[i] == x[0];
    if (same) {
        bits(s, 0, 8);
        bits(s, x[0] & 0xFFFF, 16);
        return;
    }
    u64 sum[5] = { 0 };
    int ord = 0;
    memcpy(r[0], x, n * sizeof(*x));
    for (int o = 1; o < 5; o++) {
        r[o][0] = 0;
        for (int i = n - 1; i >= o; i--) r[o][i] = r[o - 1][i] - r[o - 1][i - 1];
    }
    for (int o = 0; o < 5; o++)
        for (int i = 4; i < n; i++) sum[o] += abs(r[o][i]);
    for (int o = 1; o < 5 && n > 8; o++)
        if (sum[o] < sum[ord]) ord = o;
    const i32 *e = r[ord];
    int bp = 0, par[64] = { 0 };
    u64 best = ~0ull;
    for (int p = 0; p <= 6; p++) {
        if (n >> p << p != n || (n >> p) <= ord) break;
        u64 c = 0;
        int k[64];
        for (int q = 0; q < 1 << p; q++) {
            int a = q * (n >> p), b = a + (n >> p);
            if (!q) a = ord;
            k[q] = rice_best(e + a, b - a, &c);
        }
        if (c < best) best = c, bp = p, memcpy(par, k, sizeof(int) << p);
    }
    if (best > (u64)n * 16) {  // noise at full level: as it is
        bits(s, 1 << 1, 8);
        for (int i = 0; i < n; i++) bits(s, x[i] & 0xFFFF, 16);
        return;
    }
    bits(s, (8 | ord) << 1, 8);
    for (int i = 0; i < ord; i++) bits(s, x[i] & 0xFFFF, 16);
    bits(s, 0, 2);
    bits(s, bp, 4);
    for (int q = 0; q < 1 << bp; q++) {
        int a = q * (n >> bp), b = a + (n >> bp), k = par[q];
        if (!q) a = ord;
        bits(s, k, 4);
        for (int i = a; i < b; i++) {
            u32 v = zig(e[i]), h = v >> k;
            while (h >= 24) bits(s, 0, 24), h -= 24;
            bits(s, 1, h + 1);
            if (k) bits(s, v & ((1u << k) - 1), k);
        }
    }
}

static void flac_block(struct sndout *s, int n) {
    static _Thread_local i32 x[BLOCK];
    s->n = s->nacc = 0;
    bits(s, 0xFFF8, 16);
    bits(s, n == BLOCK ? 12 : 7, 4);
    bits(s, 10, 4);
    bits(s, s->ch - 1, 4);
    bits(s, 4, 3);
    bits(s, 0, 1);
    u32 v = s->number++;
    if (v < 0x80) bits(s, v, 8);
    else if (v < 0x800) bits(s, 0xC0 | v >> 6, 8), bits(s, 0x80 | (v & 63), 8);
    else if (v < 0x10000) bits(s, 0xE0 | v >> 12, 8), bits(s, 0x80 | (v >> 6 & 63), 8), bits(s, 0x80 | (v & 63), 8);
    else {
        bits(s, 0xF0 | (v >> 18 & 7), 8);
        for (int k = 12; k >= 0; k -= 6) bits(s, 0x80 | (v >> k & 63), 8);
    }
    if (n != BLOCK) bits(s, n - 1, 16);
    u8 c8 = 0;
    for (int i = 0; i < s->n; i++) {
        c8 ^= s->out[i];
        for (int b = 0; b < 8; b++) c8 = c8 & 0x80 ? c8 << 1 ^ 7 : c8 << 1;
    }
    bits(s, c8, 8);
    for (int c = 0; c < s->ch; c++) {
        for (int i = 0; i < n; i++) x[i] = s->in[i * s->ch + c];
        subframe(s, x, n);
    }
    if (s->nacc) bits(s, 0, 8 - s->nacc);
    u16 c16 = 0;
    for (int i = 0; i < s->n; i++) {
        c16 ^= s->out[i] << 8;
        for (int b = 0; b < 8; b++) c16 = c16 & 0x8000 ? c16 << 1 ^ 0x8005 : c16 << 1;
    }
    bits(s, c16, 16);
    if (fwrite(s->out, 1, s->n, s->f) != (size_t)s->n) s->bad = true;
}

struct sndout *sndout_open(const char *path, int ch) {
    FILE *f = fopen(path, "we");
    if (!f) return NULL;
    struct sndout *s = calloc(1, sizeof(*s));
    s->f = f;
    s->ch = CLAMP(ch, 1, 2);
    s->flac = ext_in(path, "flac");
    if (s->flac) flac_head(s);
    else wav_head(s);
    return s;
}

int sndout_write(struct sndout *s, const i16 *p, int n) {
    if (!s->flac) {
        if (fwrite(p, 2 * s->ch, n, s->f) != (size_t)n) s->bad = true;
        s->frames += n;
        return s->bad ? -1 : 0;
    }
    while (n > 0) {
        int k = MIN(n, BLOCK - s->fill);
        memcpy(s->in + s->fill * s->ch, p, k * s->ch * 2);
        p += k * s->ch;
        n -= k;
        s->fill += k;
        s->frames += k;
        if (s->fill == BLOCK) {
            flac_block(s, BLOCK);
            s->fill = 0;
        }
    }
    return s->bad ? -1 : 0;
}

// Completes the file for the moment: it can be played even if the computer is switched off now.
int sndout_keep(struct sndout *s) {
    u64 all = s->frames;
    long at = ftell(s->f);
    if (at < 0 || fseek(s->f, 0, SEEK_SET)) return s->bad = true, -1;
    if (s->flac) s->frames -= s->fill, flac_head(s);
    else wav_head(s);
    s->frames = all;
    if (fseek(s->f, at, SEEK_SET) || fflush(s->f)) s->bad = true;
    return s->bad ? -1 : 0;
}

int sndout_close(struct sndout *s) {
    if (s->flac && s->fill) flac_block(s, s->fill);
    if (fseek(s->f, 0, SEEK_SET)) s->bad = true;
    if (s->flac) flac_head(s);
    else wav_head(s);
    if (ferror(s->f)) s->bad = true;
    if (fclose(s->f)) s->bad = true;
    int r = s->bad ? -1 : 0;
    free(s);
    return r;
}
