// SPDX-License-Identifier: GPL-3.0-or-later
// System sounds, computed when they are needed: a few notes in the voice of the sound theme, with a little room around
// them.
#include "server.h"
#include <pthread.h>

enum { RATE = 48000 };

struct note {
    float at, freq, len, vol;
};

#define N(...) { __VA_ARGS__, { -1, 0, 0, 0 } }

static const struct {
    const char *name;
    struct note n[8];
    float noise;
} SOUNDS[] = {
    { "startup",
        N({ 0, 392, 1.6f, .5f }, { .14f, 523.3f, 1.5f, .5f }, { .28f, 659.3f, 1.4f, .5f }, { .46f, 784, 1.8f, .55f },
            { .46f, 261.6f, 1.8f, .4f }),
        0 },
    { "login", N({ 0, 523.3f, .8f, .5f }, { .11f, 784, 1.1f, .5f }), 0 },
    { "logout", N({ 0, 784, .7f, .45f }, { .13f, 523.3f, .8f, .45f }, { .27f, 392, 1.1f, .45f }), 0 },
    { "notify", N({ 0, 880, .5f, .45f }, { .10f, 1174.7f, .8f, .45f }), 0 },
    { "error", N({ 0, 233.1f, .35f, .6f }, { .14f, 174.6f, .55f, .6f }), 0 },
    { "volume", N({ 0, 1046.5f, .12f, .4f }), 0 },
    { "click", N({ 0, 1568, .05f, .25f }), 0 },
    { "screenshot", N({ 0, 2093, .05f, .2f }, { .07f, 1568, .07f, .2f }), .5f },
    { "trash", N({ 0, 330, .12f, .2f }, { .07f, 220, .2f, .25f }), .35f },
    { "lock", N({ 0, 659.3f, .3f, .4f }, { .09f, 440, .5f, .4f }), 0 },
    { "unlock", N({ 0, 440, .3f, .4f }, { .09f, 659.3f, .5f, .4f }), 0 },
    { "plug", N({ 0, 587.3f, .3f, .45f }, { .10f, 880, .5f, .45f }), 0 },
    { "unplug", N({ 0, 880, .3f, .45f }, { .10f, 587.3f, .5f, .45f }), 0 },
    { "alarm",
        N({ 0, 880, .25f, .7f }, { .22f, 1108.7f, .25f, .7f }, { .44f, 1318.5f, .5f, .7f }, { .9f, 880, .25f, .7f },
            { 1.12f, 1108.7f, .25f, .7f }, { 1.34f, 1318.5f, .7f, .7f }),
        0 },
    { "done", N({ 0, 659.3f, .4f, .45f }, { .10f, 830.6f, .4f, .45f }, { .20f, 987.8f, .9f, .45f }), 0 },
};

static float voice(int th, float f, float t, float len) {
    float p = 2 * (float)M_PI * f * t, att = clampf(t / 0.004f, 0, 1), k = t / len;
    if (k >= 1) return 0;
    float end = clampf((1 - k) * 8, 0, 1);
    switch (th) {
    // marimba: a bar with its overtones
    case 1:
        return att * end *
            (sinf(p) * expf(-5.5f * k) + .35f * sinf(3.93f * p) * expf(-16 * k) + .1f * sinf(9.2f * p) * expf(-30 * k));
    // glass: frequency modulation
    case 2: return att * end * .8f * sinf(p + 1.8f * expf(-3 * k) * sinf(3.501f * p)) * expf(-4 * k);
    // retro: square wave
    case 3: return att * end * .28f * (fmodf(f * t, 1) < (k < .5f ? .5f : .25f) ? 1 : -1) * (1 - k);
    case 4: return clampf(t / 0.03f, 0, 1) * end * .7f * (sinf(p) + .12f * sinf(2 * p)) * expf(-3.5f * k);  // soft
    default:
        return att * end *
            (.75f * sinf(p) + .22f * sinf(2.001f * p) * expf(-3 * k) + .16f * sinf(3.003f * p) * expf(-6 * k) +
                .12f * sinf(1.0035f * p)) *
            expf(-4.2f * k);
    }
}

i16 *sound_render(const char *name, int theme, int *frames) {
    int i = 0;
    while (i < LEN(SOUNDS) && strcmp(SOUNDS[i].name, name)) i++;
    if (i == LEN(SOUNDS)) return NULL;
    float end = 0;
    for (const struct note *n = SOUNDS[i].n; n->at >= 0; n++) end = MAX(end, n->at + n->len);
    int len = (int)((end + (theme == 3 ? 0.02f : 0.45f)) * RATE);
    float *l = calloc(len, 4), *r = calloc(len, 4);
    i16 *o = malloc((size_t)len * 4);
    if (!l || !r || !o) {
        free(l);
        free(r);
        free(o);
        return NULL;
    }
    for (const struct note *n = SOUNDS[i].n; n->at >= 0; n++) {
        int a = n->at * RATE, m = MIN((int)(n->len * RATE), len - a);
        float pan = .5f + .22f * sinf(n->freq);
        for (int k = 0; k < m; k++) {
            float v = voice(theme, n->freq, (float)k / RATE, n->len) * n->vol;
            l[a + k] += v * (1 - pan) * 1.3f;
            r[a + k] += v * pan * 1.3f;
        }
    }
    if (SOUNDS[i].noise > 0) {
        u32 z = 0x1234567;
        float lp = 0;
        for (int k = 0; k < RATE / 7 && k < len; k++) {
            z = z * 1664525 + 1013904223;
            float t = (float)k / RATE, e = expf(-t * 38) + .6f * (t > .05f ? expf(-(t - .05f) * 55) : 0);
            lp += ((i32)z / 2147483648.0f - lp) * .45f;
            l[k] += lp * e * SOUNDS[i].noise;
            r[k] += lp * e * SOUNDS[i].noise;
        }
    }
    // a small room, sides swapped
    if (theme != 3) {
        static const struct {
            float d, g;
        } TAP[] = { { .031f, .22f }, { .047f, .18f }, { .073f, .15f }, { .101f, .11f } };
        for (int t = 0; t < LEN(TAP); t++) {
            int d = TAP[t].d * RATE;
            for (int k = d; k < len; k++) {
                float a = l[k - d], b = r[k - d];
                l[k] += b * TAP[t].g;
                r[k] += a * TAP[t].g;
            }
        }
    }
    for (int k = 0; k < len; k++) {
        float f = MIN(1.0f, (len - k) / 2000.0f);
        o[k * 2] = (i16)(tanhf(l[k] * .8f) * f * 21000);
        o[k * 2 + 1] = (i16)(tanhf(r[k] * .8f) * f * 21000);
    }
    free(l);
    free(r);
    *frames = len;
    return o;
}

struct job {
    char name[24];
    int theme;
};

static void *player(void *a) {
    struct job *j = a;
    int n, f = open("/dev/audio", O_WRONLY | O_CLOEXEC);
    i16 *p = f >= 0 ? sound_render(j->name, j->theme, &n) : NULL;
    if (p) {
        size_t o = 0, all = (size_t)n * 4;
        while (o < all) {
            ssize_t w = write(f, (char *)p + o, MIN(all - o, (size_t)19200));
            if (w <= 0) break;
            o += w;
        }
        ioctl(f, VXAU_DRAIN, 0);
    }
    free(p);
    if (f >= 0) close(f);
    free(j);
    return NULL;
}

void sound_play(const char *name) {
    int t = 0;
    while (sound_themes[t] && strcmp(sound_themes[t], P.sounds)) t++;
    if (!P.ui_sounds || !sound_themes[t] || !strcmp(P.sounds, "Silent")) {
        if (strcmp(name, "alarm")) return;
        t = 0;
    }
    if (P.dnd && !strcmp(name, "notify")) return;
    struct job *j = calloc(1, sizeof(*j));
    snprintf(j->name, sizeof(j->name), "%s", name);
    j->theme = t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 << 10);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t id;
    if (pthread_create(&id, &at, player, j)) free(j);
    pthread_attr_destroy(&at);
}
