// SPDX-License-Identifier: GPL-3.0-or-later
// Short sounds that are made while they play. The sound device is open only while something can be heard.
#include "media.h"
#include "blip.h"

enum { BLOCK = 480 };
bool blip_off;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_t th;
static bool runs;
static struct voice {
    int wave, wait, left, len;
    float ph, f, glide, vol, lp, y;
} v[32];
static float sea, sea_now, sea_lp[2];
static u32 seed = 77;
static int tune, step, step_at;

static float white(void) {
    seed = seed * 1664525 + 1013904223;
    return (float)(i32)seed / 2147483648.0f;
}

static void add(float delay, int wave, float from, float to, float secs, float vol) {  // with the lock held
    int k = 0;
    for (int i = 1; i < LEN(v); i++)
        if (v[k].left && (!v[i].left || v[i].left < v[k].left)) k = i;
    int n = MAX((int)(secs * RATE), 100);
    v[k] = (struct voice){ wave, (int)(delay * RATE), n, n, 0, from / RATE, powf(to / from, 1.0f / n), vol, 0, 0 };
}

// ---- music: four chords, a bass, and a pattern of soft tones above it ----------------------------
static const struct {
    int tempo, root, minor, chords[4], wave;
    float busy;
} TUNE[] = { { 112, 45, 1, { 0, 8, 3, 10 }, W_TRI, 0.6f }, { 92, 48, 0, { 0, 9, 5, 7 }, W_SINE, 0.45f },
    { 132, 40, 1, { 0, 3, 8, 7 }, W_SQUARE, 0.7f } };

static void music(void) {
    const int k = tune - 1, bar = step / 16 % 4, s = step % 16, ch = TUNE[k].chords[bar];
    static const int UP[] = { 0, 7, 12, 15, 19, 24 };
    float hz = 440 * powf(2, (TUNE[k].root + ch - 69) / 12.0f), beat = 60.0f / TUNE[k].tempo / 4;
    if (s % 8 == 0 || s == 6 || (s == 11 && step / 16 % 2)) add(0, W_TRI, hz, hz, beat * 3.4f, 0.16f);
    seed = seed * 1664525 + 1013904223;
    if ((seed >> 16 & 1023) < 1023 * TUNE[k].busy || s % 4 == 0) {
        int n = UP[(step * 5 + (step / 7) * 3 + (seed >> 20 & 1)) % LEN(UP)];
        bool third = n % 12 == 3;  // of a major chord it is a half tone higher
        int up = n + (third && (!TUNE[k].minor || ch == 8 || ch == 3 || ch == 10));
        float f = hz * 4 * powf(2, up / 12.0f);
        add(0, TUNE[k].wave, f, f, beat * 2.6f, TUNE[k].wave == W_SQUARE ? 0.022f : 0.05f);
    }
    if (s % 4 == 2) add(0, W_NOISE, 9000, 7000, 0.04f, 0.02f);
    if (s % 8 == 0) add(0, W_SINE, 105, 48, 0.13f, 0.13f);
    step++;
}

static void mix_block(float *o) {
    memset(o, 0, BLOCK * sizeof(*o));
    if (tune)
        for (int i = 0; i < BLOCK; i++)
            if (--step_at <= 0) step_at = (int)(RATE * 60.0f / TUNE[tune - 1].tempo / 4), music();
    for (int k = 0; k < LEN(v); k++) {
        struct voice *p = &v[k];
        for (int i = 0; i < BLOCK && p->left; i++) {
            if (p->wait > 0) {
                p->wait--;
                continue;
            }
            int age = p->len - p->left;
            float env = MIN(1, age / 140.0f) * expf(-4.2f * age / p->len) * MIN(1, p->left / 300.0f), x, ph = p->ph;
            p->left--;
            if (p->wave == W_NOISE) {
                float c = clampf(p->f * 6.2832f, 0.002f, 1);
                p->lp += (white() - p->lp) * c;
                p->y += (p->lp - p->y) * c;
                x = p->y * MIN(3, 0.5f / sqrtf(c)) * 1.6f;
            } else {
                x = p->wave == W_SINE     ? sinf(ph * 6.2831853f)
                    : p->wave == W_TRI    ? 4 * fabsf(ph - 0.5f) - 1
                    : p->wave == W_SQUARE ? (ph < 0.5f ? 0.7f : -0.7f)
                                          : 1.4f * ph - 0.7f;
                if (p->wave >= W_SQUARE) x = p->lp += (x - p->lp) * clampf(p->f * 22, 0.05f, 0.6f);  // less sharp
                p->ph += p->f;
                p->ph -= floorf(p->ph);
            }
            p->f *= p->glide;
            o[i] += x * env * p->vol;
        }
    }
    if (sea > 0 || sea_now > 1e-4f)
        for (int i = 0; i < BLOCK; i++) {  // gets brighter as it gets louder
            sea_now += (sea - sea_now) * 0.0002f;
            float c = 0.02f + 0.16f * sea_now;
            sea_lp[0] += (white() - sea_lp[0]) * c;
            sea_lp[1] += (sea_lp[0] - sea_lp[1]) * c;
            o[i] += sea_lp[1] * sea_now * 1.8f;
        }
}

static void *run(void *arg) {
    (void)arg;
    struct aout o;
    if (aout_open(&o)) {
        float a[BLOCK];
        i16 b[BLOCK * 2];
        for (int idle = 0; idle < 300;) {
            pthread_mutex_lock(&m);
            mix_block(a);
            bool busy = tune || sea > 0 || sea_now > 1e-4f;
            for (int k = 0; k < LEN(v); k++) busy |= v[k].left > 0;
            idle = busy && !blip_off ? 0 : idle + 1;
            if (idle >= 300) runs = false;
            pthread_mutex_unlock(&m);
            for (int i = 0; i < BLOCK; i++) {
                float y = blip_off ? 0 : a[i] * 0.8f;
                y = y / (1 + fabsf(y) * 0.35f);
                b[i * 2] = b[i * 2 + 1] = (i16)(clampf(y, -0.98f, 0.98f) * 32767);
            }
            while (aout_delay(&o) > 0.045) usleep(3000);
            aout_write(&o, b, BLOCK);
        }
        aout_close(&o);
    } else {
        pthread_mutex_lock(&m);
        runs = false;
        for (int k = 0; k < LEN(v); k++) v[k].left = 0;
        tune = 0;
        pthread_mutex_unlock(&m);
    }
    return NULL;
}

static void need(void) {  // with the lock held
    if (runs || headless) return;
    if (th) pthread_join(th, NULL);
    runs = !pthread_create(&th, NULL, run, NULL);
}

void blip_at(float delay, int wave, float from, float to, float secs, float vol) {
    if (blip_off) return;
    pthread_mutex_lock(&m);
    add(delay, wave, from, to, secs, vol);
    need();
    pthread_mutex_unlock(&m);
}

void blip(int wave, float from, float to, float secs, float vol) { blip_at(0, wave, from, to, secs, vol); }

void blip_sea(float level) {
    pthread_mutex_lock(&m);
    sea = blip_off ? 0 : level;
    if (sea > 0) need();
    pthread_mutex_unlock(&m);
}

void blip_music(int t) {
    pthread_mutex_lock(&m);
    if (t != tune) {
        tune = CLAMP(t, 0, LEN(TUNE));
        step = step_at = 0;
        if (tune && !blip_off) need();
    }
    pthread_mutex_unlock(&m);
}

void sfx_pitch(int what, float p) {
    static const float WIN[] = { 523, 659, 784, 1047 }, LOSE[] = { 392, 330, 262 };
    switch (what) {
    case SFX_CLICK: blip(W_SINE, 900 * p, 700 * p, 0.05f, 0.18f); break;
    case SFX_HIT: blip(W_TRI, 420 * p, 380 * p, 0.09f, 0.3f); break;
    case SFX_BREAK:
        blip(W_NOISE, 5000 * p, 900, 0.12f, 0.2f);
        blip(W_TRI, 620 * p, 480 * p, 0.12f, 0.24f);
        break;
    case SFX_COIN:
        blip(W_SINE, 988 * p, 988 * p, 0.1f, 0.2f);
        blip_at(0.06f, W_SINE, 1319 * p, 1319 * p, 0.24f, 0.2f);
        break;
    case SFX_JUMP: blip(W_TRI, 260 * p, 620 * p, 0.16f, 0.26f); break;
    case SFX_SHOT: blip(W_SAW, 1100 * p, 220 * p, 0.12f, 0.1f); break;
    case SFX_BOOM:
        blip(W_NOISE, 2400 * p, 120, 0.5f, 0.55f);
        blip(W_SINE, 130 * p, 38, 0.4f, 0.4f);
        break;
    case SFX_LOSE:
        for (int i = 0; i < LEN(LOSE); i++) blip_at(i * 0.16f, W_TRI, LOSE[i], LOSE[i] * 0.98f, 0.36f, 0.26f);
        break;
    case SFX_WIN:
        for (int i = 0; i < LEN(WIN); i++) blip_at(i * 0.1f, W_TRI, WIN[i], WIN[i], 0.45f, 0.22f);
        break;
    case SFX_DROP: blip(W_SINE, 190 * p, 90 * p, 0.1f, 0.4f); break;
    case SFX_CARD: blip(W_NOISE, 6000 * p, 2600 * p, 0.06f, 0.12f); break;
    case SFX_LEVEL:
        for (int i = 0; i < 3; i++)
            blip_at(i * 0.07f, W_SQUARE, 440 * (1 + i * 0.25f), 440 * (1 + i * 0.25f), 0.16f, 0.1f);
        break;
    case SFX_TICK: blip(W_NOISE, 8000, 6000, 0.025f, 0.12f); break;
    case SFX_BAD: blip(W_SAW, 150 * p, 110 * p, 0.2f, 0.14f); break;
    case SFX_POWER: blip(W_SQUARE, 330 * p, 990 * p, 0.3f, 0.1f); break;
    case SFX_ROLL: blip(W_SINE, 1500 * p, 1200 * p, 0.045f, 0.16f); break;
    }
}

void sfx(int what) { sfx_pitch(what, 1); }
