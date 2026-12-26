// SPDX-License-Identifier: GPL-3.0-or-later
// AES-XTS with AES-NI, eight blocks at a time. Compiled with SSE enabled; callers hold kernel_fpu_begin().
#include "crypto.h"
#include <wmmintrin.h>
#include <emmintrin.h>

static inline __m128i next_tweak(__m128i t) {
    __m128i c = _mm_shuffle_epi32(_mm_srai_epi32(t, 31), 0x13);
    return _mm_xor_si128(_mm_add_epi64(t, t), _mm_and_si128(c, _mm_set_epi32(0, 1, 0, 0x87)));
}

void aes_xts_ni(const struct aes_xts *c, u64 unit, const u8 *in, u8 *out, size_t n, bool enc) {
    const __m128i *k = (const __m128i *)(enc ? c->ek : c->dk), *tk = (const __m128i *)c->tk;
    __m128i t = _mm_xor_si128(_mm_set_epi64x(0, unit), tk[0]);
    for (int r = 1; r < 14; r++) t = _mm_aesenc_si128(t, tk[r]);
    t = _mm_aesenclast_si128(t, tk[14]);
    while (n) {
        int m = n >= 128 ? 8 : (int)(n / 16);
        __m128i b[8], tw[8];
        for (int i = 0; i < m; i++) {
            tw[i] = t;
            b[i] = _mm_xor_si128(_mm_xor_si128(_mm_loadu_si128((const __m128i *)in + i), t), k[0]);
            t = next_tweak(t);
        }
        if (enc) {
            for (int r = 1; r < 14; r++)
                for (int i = 0; i < m; i++) b[i] = _mm_aesenc_si128(b[i], k[r]);
            for (int i = 0; i < m; i++) b[i] = _mm_aesenclast_si128(b[i], k[14]);
        } else {
            for (int r = 1; r < 14; r++)
                for (int i = 0; i < m; i++) b[i] = _mm_aesdec_si128(b[i], k[r]);
            for (int i = 0; i < m; i++) b[i] = _mm_aesdeclast_si128(b[i], k[14]);
        }
        for (int i = 0; i < m; i++) _mm_storeu_si128((__m128i *)out + i, _mm_xor_si128(b[i], tw[i]));
        in += m * 16;
        out += m * 16;
        n -= m * 16;
    }
}
