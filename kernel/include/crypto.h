// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kernel.h"
void chacha20_block(const u32 key[8], u64 counter, u64 nonce, u8 out[64]);
void blake2b(void *out, size_t outlen, const void *in, size_t inlen, const void *key, size_t keylen);
void sha256(const void *data, size_t n, u8 out[32]);
// Argon2id, one lane. Allocates mem_kib of memory; returns 0 or -ENOMEM.
int argon2id(
    const void *pass, u32 passlen, const void *salt, u32 saltlen, u32 mem_kib, u32 passes, void *out, u32 outlen);

struct aes_xts {
    u32 ek[60] __attribute__((aligned(16))), dk[60] __attribute__((aligned(16))), tk[60] __attribute__((aligned(16)));
};

void aes_xts_init(struct aes_xts *c, const u8 key[64]);
void aes_xts_crypt(struct aes_xts *c, u64 unit, const u8 *in, u8 *out, size_t n, bool encrypt);  // n: multiple of 16
