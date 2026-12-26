// SPDX-License-Identifier: GPL-3.0-or-later
// ChaCha20, BLAKE2b, SHA-256, Argon2id (RFC 9106) and AES-256-XTS (with a portable fallback for CPUs without AES-NI).
#include "crypto.h"
#include "sched.h"

#define ROL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

void chacha20_block(const u32 key[8], u64 ctr, u64 nonce, u8 out[64]) {
    u32 s[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, key[0], key[1], key[2], key[3], key[4], key[5],
        key[6], key[7], (u32)ctr, (u32)(ctr >> 32), (u32)nonce, (u32)(nonce >> 32) },
        x[16];
    memcpy(x, s, 64);
#define QR(a, b, c, d)                 \
    do {                               \
        x[a] += x[b];                  \
        x[d] = ROL32(x[d] ^ x[a], 16); \
        x[c] += x[d];                  \
        x[b] = ROL32(x[b] ^ x[c], 12); \
        x[a] += x[b];                  \
        x[d] = ROL32(x[d] ^ x[a], 8);  \
        x[c] += x[d];                  \
        x[b] = ROL32(x[b] ^ x[c], 7);  \
    } while (0)
    for (int i = 0; i < 10; i++) {
        QR(0, 4, 8, 12);
        QR(1, 5, 9, 13);
        QR(2, 6, 10, 14);
        QR(3, 7, 11, 15);
        QR(0, 5, 10, 15);
        QR(1, 6, 11, 12);
        QR(2, 7, 8, 13);
        QR(3, 4, 9, 14);
    }
    for (int i = 0; i < 16; i++) {
        x[i] += s[i];
        memcpy(out + i * 4, &x[i], 4);
    }
}

// ---- SHA-256 ------------------------------------------------------------------------------------
static const u32 K256[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152,
    0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138,
    0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70,
    0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa,
    0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static void sha_block(u32 h[8], const u8 *p) {
    u32 w[64], a[8];
    for (int i = 0; i < 16; i++) w[i] = (u32)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3),
            s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(a, h, 32);
    for (int i = 0; i < 64; i++) {
        u32 t1 = a[7] + (ROR32(a[4], 6) ^ ROR32(a[4], 11) ^ ROR32(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) +
            K256[i] + w[i];
        u32 t2 = (ROR32(a[0], 2) ^ ROR32(a[0], 13) ^ ROR32(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
        a[7] = a[6];
        a[6] = a[5];
        a[5] = a[4];
        a[4] = a[3] + t1;
        a[3] = a[2];
        a[2] = a[1];
        a[1] = a[0];
        a[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += a[i];
}

void sha256(const void *data, size_t n, u8 out[32]) {
    u32 h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const u8 *p = data;
    u8 b[128] = { 0 };
    size_t l = n;
    for (; l >= 64; l -= 64, p += 64) sha_block(h, p);
    memcpy(b, p, l);
    b[l] = 0x80;
    size_t t = l < 56 ? 64 : 128;
    u64 bits = n * 8;
    for (int i = 0; i < 8; i++) b[t - 1 - i] = bits >> (8 * i);
    for (size_t o = 0; o < t; o += 64) sha_block(h, b + o);
    for (int i = 0; i < 32; i++) out[i] = h[i / 4] >> (24 - 8 * (i % 4));
}

// ---- BLAKE2b ------------------------------------------------------------------------------------
static const u64 B2IV[8] = { 0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
    0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179 };
static const u8 SIG[12][16] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 }, { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
    { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 }, { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
    { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 }, { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
    { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 }, { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
    { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 } };

struct b2 {
    u64 h[8], t;
    u8 buf[128];
    size_t n, outlen;
};

static void b2_compress(struct b2 *s, bool last) {
    u64 v[16], m[16];
    memcpy(m, s->buf, 128);
    memcpy(v, s->h, 64);
    memcpy(v + 8, B2IV, 64);
    v[12] ^= s->t;
    if (last) v[14] = ~v[14];
#define G(a, b, c, d, x, y)            \
    do {                               \
        v[a] += v[b] + (x);            \
        v[d] = ROR64(v[d] ^ v[a], 32); \
        v[c] += v[d];                  \
        v[b] = ROR64(v[b] ^ v[c], 24); \
        v[a] += v[b] + (y);            \
        v[d] = ROR64(v[d] ^ v[a], 16); \
        v[c] += v[d];                  \
        v[b] = ROR64(v[b] ^ v[c], 63); \
    } while (0)
    for (int r = 0; r < 12; r++) {
        const u8 *g = SIG[r];
        G(0, 4, 8, 12, m[g[0]], m[g[1]]);
        G(1, 5, 9, 13, m[g[2]], m[g[3]]);
        G(2, 6, 10, 14, m[g[4]], m[g[5]]);
        G(3, 7, 11, 15, m[g[6]], m[g[7]]);
        G(0, 5, 10, 15, m[g[8]], m[g[9]]);
        G(1, 6, 11, 12, m[g[10]], m[g[11]]);
        G(2, 7, 8, 13, m[g[12]], m[g[13]]);
        G(3, 4, 9, 14, m[g[14]], m[g[15]]);
    }
    for (int i = 0; i < 8; i++) s->h[i] ^= v[i] ^ v[i + 8];
}

static void b2_update(struct b2 *s, const void *in, size_t n) {
    const u8 *p = in;
    while (n) {
        if (s->n == 128) {
            s->t += 128;
            b2_compress(s, false);
            s->n = 0;
        }
        size_t c = MIN(n, 128 - s->n);
        memcpy(s->buf + s->n, p, c);
        s->n += c;
        p += c;
        n -= c;
    }
}

static void b2_init(struct b2 *s, size_t outlen, const void *key, size_t kl) {
    memcpy(s->h, B2IV, 64);
    s->h[0] ^= 0x01010000 ^ (kl << 8) ^ outlen;
    s->t = 0;
    s->n = 0;
    s->outlen = outlen;
    if (kl) {
        u8 b[128] = { 0 };
        memcpy(b, key, kl);
        b2_update(s, b, 128);
    }
}

static void b2_final(struct b2 *s, void *out) {
    s->t += s->n;
    memset(s->buf + s->n, 0, 128 - s->n);
    b2_compress(s, true);
    memcpy(out, s->h, s->outlen);
}

void blake2b(void *out, size_t ol, const void *in, size_t n, const void *key, size_t kl) {
    struct b2 s;
    b2_init(&s, ol, key, kl);
    b2_update(&s, in, n);
    b2_final(&s, out);
}

// ---- Argon2id -----------------------------------------------------------------------------------
static void hash_long(u8 *out, u32 ol, const void *in, size_t n) {
    struct b2 s;
    u8 v[64];
    b2_init(&s, MIN(ol, 64u), NULL, 0);
    b2_update(&s, &ol, 4);
    b2_update(&s, in, n);
    if (ol <= 64) {
        b2_final(&s, out);
        return;
    }
    b2_final(&s, v);
    memcpy(out, v, 32);
    out += 32;
    ol -= 32;
    while (ol > 64) {
        blake2b(v, 64, v, 64, NULL, 0);
        memcpy(out, v, 32);
        out += 32;
        ol -= 32;
    }
    blake2b(v, ol, v, 64, NULL, 0);
    memcpy(out, v, ol);
}

#define BM(x, y) ((x) + (y) + 2 * (u64)(u32)(x) * (u32)(y))
#define AG(a, b, c, d)        \
    do {                      \
        a = BM(a, b);         \
        d = ROR64(d ^ a, 32); \
        c = BM(c, d);         \
        b = ROR64(b ^ c, 24); \
        a = BM(a, b);         \
        d = ROR64(d ^ a, 16); \
        c = BM(c, d);         \
        b = ROR64(b ^ c, 63); \
    } while (0)
#define AP(v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, va, vb, vc, vd, ve, vf) \
    do {                                                                   \
        AG(v0, v4, v8, vc);                                                \
        AG(v1, v5, v9, vd);                                                \
        AG(v2, v6, va, ve);                                                \
        AG(v3, v7, vb, vf);                                                \
        AG(v0, v5, va, vf);                                                \
        AG(v1, v6, vb, vc);                                                \
        AG(v2, v7, v8, vd);                                                \
        AG(v3, v4, v9, ve);                                                \
    } while (0)

static void fill_block(const u64 *p, const u64 *r, u64 *out, bool xor, u64 *R, u64 *Z) {
    for (int i = 0; i < 128; i++) R[i] = p[i] ^ r[i];
    memcpy(Z, R, 1024);
    if (xor)
        for (int i = 0; i < 128; i++) Z[i] ^= out[i];
    for (int i = 0; i < 8; i++) {
        u64 *v = R + 16 * i;
        AP(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
    }
    for (int i = 0; i < 8; i++) {
        u64 *v = R + 2 * i;
        AP(v[0], v[1], v[16], v[17], v[32], v[33], v[48], v[49], v[64], v[65], v[80], v[81], v[96], v[97], v[112],
            v[113]);
    }
    for (int i = 0; i < 128; i++) out[i] = Z[i] ^ R[i];
}

int argon2id(const void *pass, u32 pl, const void *salt, u32 sl, u32 mem, u32 passes, void *out, u32 ol) {
    u32 blocks = mem / 4 * 4, seg = blocks / 4;
    u64 *B = vmalloc((u64)blocks * 1024), *tmp = kmalloc(5 * 1024);
    if (!B || !tmp) {
        vfree(B);
        kfree(tmp);
        return -ENOMEM;
    }
    u64 *R = tmp, *Z = tmp + 128, *addr = tmp + 256, *inp = tmp + 384, *zero = tmp + 512;
    u8 h0[72], b0[1024];
    struct b2 s;
    u32 v, z = 0;
    b2_init(&s, 64, NULL, 0);
#define U32(x) \
    v = (x);   \
    b2_update(&s, &v, 4)
    U32(1);
    U32(ol);
    U32(mem);
    U32(passes);
    U32(0x13);
    U32(2);
    U32(pl);
    b2_update(&s, pass, pl);
    U32(sl);
    b2_update(&s, salt, sl);
    b2_update(&s, &z, 4);
    b2_update(&s, &z, 4);
    b2_final(&s, h0);
    for (u32 i = 0; i < 2; i++) {
        memcpy(h0 + 64, &i, 4);
        memcpy(h0 + 68, &z, 4);
        hash_long(b0, 1024, h0, 72);
        memcpy(B + i * 128, b0, 1024);
    }
    memset(zero, 0, 1024);
    for (u32 pass_n = 0; pass_n < passes; pass_n++)
        for (u32 sli = 0; sli < 4; sli++) {
            bool indep = pass_n == 0 && sli < 2;  // the "id" part: data-independent first half
            if (indep) {
                memset(inp, 0, 1024);
                inp[0] = pass_n;
                inp[2] = sli;
                inp[3] = blocks;
                inp[4] = passes;
                inp[5] = 2;
            }
            for (u32 i = 0; i < seg; i++) {
                if (indep && (i % 128 == 0)) {
                    inp[6]++;
                    fill_block(zero, inp, addr, false, R, Z);
                    fill_block(zero, addr, addr, false, R, Z);
                }
                if (pass_n == 0 && sli == 0 && i < 2) continue;
                u32 cur = sli * seg + i, prev = cur ? cur - 1 : blocks - 1;
                u64 rnd = indep ? addr[i % 128] : B[(u64)prev * 128];
                u32 area = pass_n == 0 ? cur - 1 : blocks - seg + i - 1;
                u64 x = rnd & 0xffffffff;
                x = (x * x) >> 32;
                u32 rel = area - 1 - (u32)((area * x) >> 32);
                u32 start = pass_n == 0 || sli == 3 ? 0 : (sli + 1) * seg;
                fill_block(
                    B + (u64)prev * 128, B + (u64)((start + rel) % blocks) * 128, B + (u64)cur * 128, pass_n > 0, R, Z);
                if (!(i & 1023)) yield();  // long computation: let others run
            }
        }
    hash_long(out, ol, B + (u64)(blocks - 1) * 128, 1024);
    memset(B, 0, (u64)blocks * 1024);
    vfree(B);
    kfree(tmp);
    return 0;
}

// ---- AES-256-XTS --------------------------------------------------------------------------------
static u8 sbox[256], inv_sbox[256];
static u8 xt(u8 x) { return (x << 1) ^ ((x >> 7) * 0x1b); }

static void aes_tables(void) {
    if (sbox[0]) return;
    u8 p = 1, q = 1;
    do {
        p = p ^ xt(p);
        q ^= q << 1;
        q ^= q << 2;
        q ^= q << 4;
        if (q & 0x80) q ^= 0x09;
        u8 x = q ^ (u8)(q << 1 | q >> 7) ^ (u8)(q << 2 | q >> 6) ^ (u8)(q << 3 | q >> 5) ^ (u8)(q << 4 | q >> 4);
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) inv_sbox[sbox[i]] = i;
}

static u32 subw(u32 w) {
    return sbox[w & 255] | sbox[w >> 8 & 255] << 8 | sbox[w >> 16 & 255] << 16 | (u32)sbox[w >> 24] << 24;
}

static void aes_expand(u32 *w, const u8 *key) {
    memcpy(w, key, 32);
    u8 rc = 1;
    for (int i = 8; i < 60; i++) {
        u32 t = w[i - 1];
        if (i % 8 == 0) {
            t = subw(ROR32(t, 8)) ^ rc;
            rc = xt(rc);
        } else if (i % 8 == 4) t = subw(t);
        w[i] = w[i - 8] ^ t;
    }
}

static u8 mul(u8 a, u8 b) {
    u8 r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xt(a);
        b >>= 1;
    }
    return r;
}

static u32 inv_mix(u32 w) {
    u8 a[4];
    memcpy(a, &w, 4);
    u8 r[4];
    for (int i = 0; i < 4; i++)
        r[i] = mul(a[i], 14) ^ mul(a[(i + 1) & 3], 11) ^ mul(a[(i + 2) & 3], 13) ^ mul(a[(i + 3) & 3], 9);
    memcpy(&w, r, 4);
    return w;
}

static void aes_enc(const u32 *k, u8 s[16]) {
    u32 *w = (u32 *)s;
    u8 t[16];
    for (int i = 0; i < 4; i++) w[i] ^= k[i];
    for (int r = 1; r <= 14; r++) {
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < 4; i++) t[c * 4 + i] = sbox[s[((c + i) & 3) * 4 + i]];
        for (int c = 0; c < 4; c++) {
            u8 *a = t + c * 4;
            if (r < 14) {
                u8 x = a[0] ^ a[1] ^ a[2] ^ a[3], a0 = a[0];
                a[0] ^= x ^ xt(a[0] ^ a[1]);
                a[1] ^= x ^ xt(a[1] ^ a[2]);
                a[2] ^= x ^ xt(a[2] ^ a[3]);
                a[3] ^= x ^ xt(a[3] ^ a0);
            }
        }
        memcpy(s, t, 16);
        for (int i = 0; i < 4; i++) w[i] ^= k[r * 4 + i];
    }
}

static void aes_dec(const u32 *k, u8 s[16]) {  // k: equivalent-inverse schedule, last round first
    u32 *w = (u32 *)s;
    u8 t[16];
    for (int i = 0; i < 4; i++) w[i] ^= k[i];
    for (int r = 1; r <= 14; r++) {
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < 4; i++) t[c * 4 + i] = inv_sbox[s[((c - i) & 3) * 4 + i]];
        memcpy(s, t, 16);
        if (r < 14)
            for (int c = 0; c < 4; c++) w[c] = inv_mix(w[c]);
        for (int i = 0; i < 4; i++) w[i] ^= k[r * 4 + i];
    }
}

void aes_xts_init(struct aes_xts *c, const u8 key[64]) {
    aes_tables();
    aes_expand(c->ek, key);
    aes_expand(c->tk, key + 32);
    for (int r = 0; r <= 14; r++)
        for (int i = 0; i < 4; i++) {
            u32 w = c->ek[(14 - r) * 4 + i];
            c->dk[r * 4 + i] = r == 0 || r == 14 ? w : inv_mix(w);
        }
}

void aes_xts_ni(const struct aes_xts *c, u64 unit, const u8 *in, u8 *out, size_t n, bool enc);  // aesni.c

void aes_xts_crypt(struct aes_xts *c, u64 unit, const u8 *in, u8 *out, size_t n, bool enc) {
    if (cpu_feat.aesni) {
        kernel_fpu_begin();
        aes_xts_ni(c, unit, in, out, n, enc);
        kernel_fpu_end();
        return;
    }
    u64 t[2] = { unit, 0 };
    aes_enc(c->tk, (u8 *)t);
    for (size_t o = 0; o < n; o += 16) {
        u64 b[2];
        memcpy(b, in + o, 16);
        b[0] ^= t[0];
        b[1] ^= t[1];
        if (enc) aes_enc(c->ek, (u8 *)b);
        else aes_dec(c->dk, (u8 *)b);
        b[0] ^= t[0];
        b[1] ^= t[1];
        memcpy(out + o, b, 16);
        u64 carry = t[1] >> 63;
        t[1] = t[1] << 1 | t[0] >> 63;
        t[0] = t[0] << 1 ^ (carry * 0x87);
    }
}
