// SPDX-License-Identifier: GPL-3.0-or-later
// The sounds of Vectra Ambience. Four building blocks make all of them: noise through filters that wander, tones that
// die away (drops, knocks, bells), tones that glide (bubbles, birds) and rows of pulses (crickets, voices far away).
// Every sound writes one block of stereo; the mixer adds distance, place and a little echo.
#include "nature.h"
#pragma GCC optimize("O3", "fast-math")

#define PI 3.14159265f
volatile float nature_flash;

// ---- building blocks ----------------------------------------------------------------------------
static inline float white(struct voice *v) {
    u32 x = v->rnd;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    v->rnd = x;
    return (i32)x * 4.6566129e-10f;
}

static inline float uni(struct voice *v) { return white(v) * 0.5f + 0.5f; }
static inline float between(struct voice *v, float a, float b) { return a + (b - a) * uni(v); }
static float expo(struct voice *v, float mean) { return -logf(uni(v) + 1e-7f) * mean; }

static inline float sine(float turns) {  // of a full circle; good to a thousandth
    float p = turns - floorf(turns + 0.5f), s = p * (8 - 16 * fabsf(p));
    return s * (0.775f + 0.225f * fabsf(s));
}

static inline float pole(float hz) { return 1 - expf(-2 * PI * MIN(hz, 20000) / RATE); }

struct co {
    float a1, a2, a3, k;
};

static struct co co(float hz, float q) {
    float g = tanf(PI * clampf(hz, 10, 21000) / RATE), k = 1 / q, a1 = 1 / (1 + g * (g + k));
    return (struct co){ a1, g * a1, g * g * a1, k };
}

static inline float band(struct svf *s, const struct co *c, float x) {  // the loudest frequency keeps its strength
    float v3 = x - s->y, v1 = c->a1 * s->x + c->a2 * v3, v2 = s->y + c->a2 * s->x + c->a3 * v3;
    s->x = 2 * v1 - s->x;
    s->y = 2 * v2 - s->y;
    return v1 * c->k;
}

static inline float low(struct svf *s, const struct co *c, float x) {
    float v3 = x - s->y, v1 = c->a1 * s->x + c->a2 * v3, v2 = s->y + c->a2 * s->x + c->a3 * v3;
    s->x = 2 * v1 - s->x;
    s->y = 2 * v2 - s->y;
    return v2;
}

static float wander(
    struct slow *s, struct voice *v, float every, int n) {  // 0..1, looks for a new place every so many seconds
    s->hold -= n / (float)RATE;
    if (s->hold <= 0) {
        s->to = uni(v);
        s->hold = every * between(v, 0.4f, 1.6f);
    }
    s->v += (s->to - s->v) * (1 - expf(-n / (RATE * every * 0.45f)));
    return s->v;
}

static void ping(struct voice *v, int at, float hz, float decay, float amp, float pan) {
    struct grain *g = &v->g[v->ng = (v->ng + 1) % LEN(v->g)];
    float r = expf(-1 / (decay * RATE)), w = 2 * PI * MIN(hz, 20000) / RATE;
    pan = clampf(pan, -1, 1);
    *g = (struct grain){ 0, -amp * sinf(w) / r, 2 * r * cosf(w), r * r, sqrtf(0.5f - 0.5f * pan),
        sqrtf(0.5f + 0.5f * pan), (int)(decay * 6 * RATE), at };
}

static void glide(struct voice *v, int at, float hz, float rise, float secs, float amp, float pan) {
    struct chirp *c = &v->c[v->nc = (v->nc + 1) % LEN(v->c)];
    float n = secs * RATE;
    pan = clampf(pan, -1, 1);
    *c = (struct chirp){ 0, hz / RATE, powf(rise, 1 / n), amp, expf(-5 / n), sqrtf(0.5f - 0.5f * pan),
        sqrtf(0.5f + 0.5f * pan), (int)n, at, 0 };
}

static void tones(struct voice *v, int n) {  // everything that was started with ping() and glide()
    for (int i = 0; i < LEN(v->g); i++) {
        struct grain *g = &v->g[i];
        if (g->left <= 0) continue;
        float y1 = g->y1, y2 = g->y2;
        for (int k = g->at; k < n; k++) {
            float y = g->k1 * y1 - g->k2 * y2;
            y2 = y1;
            y1 = y;
            v->L[k] += y * g->l;
            v->R[k] += y * g->r;
        }
        g->y1 = y1;
        g->y2 = y2;
        g->left -= n - g->at;
        g->at = 0;
    }
    for (int i = 0; i < LEN(v->c); i++) {
        struct chirp *c = &v->c[i];
        for (int k = c->at; k < n && c->left > 0; k++, c->left--) {
            float in = c->age < 96 ? ++c->age / 96.0f : 1, y = sine(c->ph) * c->amp * in;
            c->ph += c->w;
            if (c->ph > 1) c->ph -= 1;
            c->w *= c->up;
            c->amp *= c->dec;
            v->L[k] += y * c->l;
            v->R[k] += y * c->r;
        }
        c->at = 0;
    }
}

// calls for every event of a random row; slot: which clock of the voice; mean: seconds between two
#define EVENTS(slot, mean, n) for (int at; (at = due(v, slot, mean, n)) >= 0;)

static int due(struct voice *v, int slot, float mean, int n) {
    if (v->next[slot] < n) {
        int at = MAX(0, (int)v->next[slot]);
        v->next[slot] += MAX(1, expo(v, mean) * RATE);
        return at;
    }
    v->next[slot] -= n;
    return -1;
}

// noise of any colour, wide; z: four places of the voice; lp/hp in Hz
static void wash(struct voice *v, int n, float *z, float lp, float hp, float gain) {
    float a = pole(lp), b = pole(hp);
    for (int i = 0; i < n; i++) {
        z[0] += (white(v) - z[0]) * a;
        z[1] += (z[0] - z[1]) * b;
        z[2] += (white(v) - z[2]) * a;
        z[3] += (z[2] - z[3]) * b;
        v->L[i] += (z[0] - z[1]) * gain;
        v->R[i] += (z[2] - z[3]) * gain;
    }
}

// ---- rain and storm -----------------------------------------------------------------------------
static void rain(struct voice *v, int n) {  // a: how much, b: what it falls on
    float a = v->a, swell = 0.86f + 0.28f * wander(&v->s[0], v, 7, n), soft = 1 - 0.45f * v->b;
    wash(v, n, v->z, 5200 + 3500 * a, 900 - 300 * a, (0.10f + 0.34f * a * a) * swell * soft);
    wash(v, n, v->z + 4, 1300 + 900 * a, 220, (0.06f + 0.16f * a) * swell);
    EVENTS(0, 1 / (60 + 900 * a), n) {  // fine drops
        float u = uni(v), e = uni(v);
        ping(v, at, 1700 + 6500 * u * u, between(v, 0.0006f, 0.0026f),
            (0.03f + 0.30f * e * e * e) * (0.7f + 0.3f * a) * soft, white(v));
    }
    EVENTS(1, 1 / (6 + 55 * a), n) {  // fat ones: the thing they fall on sounds
        float e = uni(v), hz = v->b < 0.5f ? between(v, 500, 1900) : between(v, 170 + 300 * (1 - v->b), 900);
        ping(v, at, hz, between(v, 0.003f, 0.007f + 0.016f * v->b), 0.04f + (0.10f + 0.30f * v->b) * e * e,
            white(v) * 0.9f);
    }
    tones(v, n);
}

static void thunder(
    struct voice *v, int n) {  // a: how often, b: how near; z0..3 rumble, z5 strength, z6 pushes left, z7 brightness
    float near = v->b;
    if (!v->t) v->next[0] = RATE * 2.5;
    v->t++;
    EVENTS(0, 46 - 38 * v->a, n) {
        float big = between(v, 0.35f, 1);
        v->z[6] = 4 + (int)(uni(v) * 7);
        v->z[7] = big;
        v->next[1] = at;
        v->next[0] += RATE * 7;
        nature_flash = big * (0.4f + 0.6f * near);
        v->n[0] = near > 0.25f ? 5 + (int)(uni(v) * 9) : 0;  // the crack: torn noise
        v->next[2] = at;
    }
    while (v->n[0] > 0 && v->next[2] < n) {
        v->z[9] = MIN(v->z[9] + near * near * v->z[7] * between(v, 0.3f, 1), 1.3f);
        v->n[0]--;
        v->next[2] += between(v, 0.008f, 0.09f) * RATE;
    }
    if (v->n[0] > 0) v->next[2] -= n;
    float tear = expf(-1 / (RATE * 0.055f)), c1 = pole(900 + 5200 * MIN(v->z[9], 1)), c2 = pole(260);
    while (v->z[6] > 0 && v->next[1] < n) {
        v->z[5] += v->z[7] * between(v, 0.25f, 0.95f);
        v->z[6]--;
        v->next[1] += between(v, 0.12f, 1.3f) * RATE;
    }
    if (v->z[6] > 0) v->next[1] -= n;
    float fall = expf(-1 / (RATE * (0.75f + 0.5f * (1 - near)))), e = v->z[5],
          a = pole(55 + 260 * near * MIN(e, 1.6f) + 60 * e), b = pole(24);
    for (int i = 0; i < n; i++) {
        e *= fall;
        v->z[8] += (e - v->z[8]) * 0.0007f;
        v->z[9] *= tear;
        for (int k = 0; k < 2; k++) {
            float *z = v->z + 10 + k * 4;
            z[0] += (white(v) - z[0]) * a;
            z[1] += (z[0] - z[1]) * a;
            z[2] += (z[1] - z[2]) * b;
            float y = (z[1] - z[2]) * v->z[8] * (5.2f - 2.8f * near), w = white(v), *q = v->z + 18 + k * 2;
            y = y / (1 + 0.6f * fabsf(y));
            q[0] += (w - q[0]) * c1;
            q[1] += (q[0] - q[1]) * c2;
            y += (q[0] - q[1]) * v->z[9] * 0.8f;
            if (k) v->R[i] += y;
            else v->L[i] += y;
        }
    }
    v->z[5] = MIN(e, 3);
    tones(v, n);
}

static float gust(struct voice *v, int n, int slot, float every) {  // wind: long swells with short ones inside
    float g = 0.68f * wander(&v->s[slot], v, every, n) + 0.32f * wander(&v->s[slot + 1], v, every * 0.23f, n);
    return clampf(g * 1.45f - 0.18f, 0, 1);
}

static void wind(struct voice *v, int n) {  // a: strength, b: howling
    float g = gust(v, n, 0, 5.5f - 2 * v->a);
    v->z[20] += (g - v->z[20]) * 0.05f;  // the right ear hears it a little later
    float h = v->z[20], s = 0.25f + 0.75f * v->a;
    float a = pole(140 + (320 + 900 * v->a) * g), b = pole(140 + (320 + 900 * v->a) * h);
    struct co c1 = co(330 + 420 * g * s, 9), c2 = co(345 + 420 * h * s, 9), c3 = co(610 + 720 * g * s, 14),
              c4 = co(640 + 720 * h * s, 14);
    float gl = (0.22f + 1.15f * g) * s, gr = (0.22f + 1.15f * h) * s, hw = v->b * (0.5f + 1.6f * s);
    for (int i = 0; i < n; i++) {
        float l = white(v), r = white(v);
        v->z[0] += (l - v->z[0]) * a;
        v->z[1] += (v->z[0] - v->z[1]) * a;
        v->z[2] += (r - v->z[2]) * b;
        v->z[3] += (v->z[2] - v->z[3]) * b;
        v->L[i] += v->z[1] * gl * 2.2f + (band(&v->f[0], &c1, l) * 0.9f + band(&v->f[2], &c3, l) * 0.5f) * hw * g * g;
        v->R[i] += v->z[3] * gr * 2.2f + (band(&v->f[1], &c2, r) * 0.9f + band(&v->f[3], &c4, r) * 0.5f) * hw * h * h;
    }
}

static void leaves(struct voice *v, int n) {  // a: wind, b: dry leaves
    float g = gust(v, n, 0, 4), h = gust(v, n, 2, 5), f = pole(9);
    float gl = 0.03f + (0.2f + 1.0f * v->a) * g * (0.25f + 0.75f * g),
          gr = 0.03f + (0.2f + 1.0f * v->a) * h * (0.25f + 0.75f * h);
    struct co c1 = co(2600 + 1500 * v->b, 0.7f), c2 = co(3000 + 1500 * v->b, 0.7f);
    for (int i = 0; i < n; i++) {
        float l = white(v), r = white(v);
        v->z[0] += (fabsf(white(v)) - v->z[0]) * f;  // flutter
        v->z[1] += (fabsf(white(v)) - v->z[1]) * f;
        v->L[i] += band(&v->f[0], &c1, l) * gl * (v->z[0] * 3.2f - 1.05f + 0.35f) * 1.5f;
        v->R[i] += band(&v->f[1], &c2, r) * gr * (v->z[1] * 3.2f - 1.05f + 0.35f) * 1.5f;
    }
    EVENTS(0, 1 / (3 + 260 * v->b * (g + h) * (0.3f + v->a)), n)
    ping(v, at, between(v, 2200, 7000), between(v, 0.0005f, 0.002f), 0.22f * uni(v) * uni(v), white(v));
    tones(v, n);
}

// ---- water --------------------------------------------------------------------------------------
static void waves(struct voice *v, int n) {               // a: size, b: from sand to pebbles
    wash(v, n, v->z + 8, 260, 40, 0.10f + 0.16f * v->a);  // the sea behind
    for (int k = 0; k < 3; k++) {
        struct bird *w = &v->u.b[k];  // t: where in the wave, len: its length
        if (!w->len)
            w->len = between(v, 8, 13), w->t = k / 3.0f * w->len, w->amp = between(v, 0.6f, 1),
            w->l = between(v, 0.5f, 1), w->r = 1.5f - w->l;
        float p = w->t / w->len, e, bright, hiss = 0;
        if (p < 0.42f) {
            float x = p / 0.42f;
            e = 0.45f * powf(x, 2.4f);
            bright = 0.05f + 0.22f * x;
        } else if (p < 0.54f) {
            float x = smooth((p - 0.42f) / 0.12f);
            e = 0.45f + 0.55f * x;
            bright = 0.27f + 0.73f * x;
        } else {
            float x = (p - 0.54f) / 0.46f;
            e = powf(1 - x, 1.7f);
            bright = 1 - 0.55f * x;
            hiss = (1 - x) * MIN(1, x * 6);
        }
        float amp = w->amp * (0.45f + 0.55f * v->a), a = pole(170 + 4300 * bright * bright),
              hp = pole(60 + 260 * bright), h = pole(3400);
        e *= amp;
        for (int i = 0; i < n; i++) {
            w->f0 += (e - w->f0) * 0.0025f;  // strength, without steps
            float l = white(v), r = white(v), *z = v->z + 12 + k * 4;
            z[0] += (l - z[0]) * a;
            z[1] += (z[0] - z[1]) * hp;
            z[2] += (r - z[2]) * a;
            z[3] += (z[2] - z[3]) * hp;
            v->z[k * 2] += (l - v->z[k * 2]) * h;
            v->z[k * 2 + 1] += (r - v->z[k * 2 + 1]) * h;
            v->L[i] += ((z[0] - z[1]) * 1.15f + (l - v->z[k * 2]) * hiss * 0.16f) * w->f0 * w->l;
            v->R[i] += ((z[2] - z[3]) * 1.15f + (r - v->z[k * 2 + 1]) * hiss * 0.16f) * w->f0 * w->r;
        }
        if (hiss > 0 && v->b > 0.02f)  // pebbles roll back
            for (int i = 0, m = (int)(hiss * v->b * 9 * amp + uni(v)); i < m; i++)
                ping(v, (int)(uni(v) * n), between(v, 900, 4200), between(v, 0.001f, 0.004f),
                    0.16f * uni(v) * uni(v) * amp, (w->r - w->l) + white(v) * 0.6f);
        w->t += n / (float)RATE;
        if (w->t >= w->len)
            w->t = 0, w->len = between(v, 7, 12) + 4 * v->a, w->amp = between(v, 0.5f, 1), w->l = between(v, 0.5f, 1),
            w->r = 1.5f - w->l;
    }
    tones(v, n);
}

static void stream(struct voice *v, int n) {  // a: how much water, b: how deep
    float s = 0.8f + 0.4f * wander(&v->s[0], v, 2.5f, n);
    wash(v, n, v->z, 2600 - 1100 * v->b, 420 - 200 * v->b, (0.05f + 0.13f * v->a) * s);
    EVENTS(0, 1 / (45 + 210 * v->a), n) {
        float u = uni(v), hz = (420 - 170 * v->b) * powf(7.5f - 3 * v->b, u), e = uni(v);
        glide(v, at, hz, between(v, 1.02f, 1.6f), between(v, 0.018f, 0.05f) * (1 + 500 / hz),
            (0.05f + 0.26f * e * e) * s, white(v));
    }
    tones(v, n);
}

static void waterfall(struct voice *v, int n) {  // a: size, b: how close the spray is
    float s = 0.94f + 0.12f * wander(&v->s[0], v, 3, n);
    wash(v, n, v->z, 1500 + 1200 * v->a, 120, 0.42f * s);
    wash(v, n, v->z + 4, 160, 25, (0.3f + 0.9f * v->a) * s);
    wash(v, n, v->z + 8, 11000, 2600, (0.03f + 0.20f * v->b) * s);
    EVENTS(0, 1 / (20 + 160 * v->b), n)
    ping(v, at, between(v, 700, 3800), between(v, 0.001f, 0.005f), 0.16f * uni(v) * uni(v), white(v));
    tones(v, n);
}

static void under(struct voice *v, int n) {  // under water; a: depth, b: bubbles
    float m = wander(&v->s[0], v, 5, n), a = pole(620 - 380 * v->a + 180 * m), h = pole(35), g = 1.5f + 1.3f * v->a;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) {
            float *z = v->z + 12 + k * 4;
            z[0] += (white(v) - z[0]) * a;
            z[1] += (z[0] - z[1]) * a;
            z[2] += (z[1] - z[2]) * h;
            (k ? v->R : v->L)[i] += (z[1] - z[2]) * g;
        }
    if (v->n[0] > 0)
        while (v->n[0] > 0 && v->next[1] < n) {
            v->z[8] *= between(v, 0.94f, 1.09f);
            glide(v, MAX(0, (int)v->next[1]), v->z[8] * between(v, 0.8f, 1.3f), between(v, 1.3f, 2.1f),
                between(v, 0.05f, 0.13f), 0.25f + 0.4f * uni(v), v->z[9] + white(v) * 0.2f);
            v->n[0]--;
            v->next[1] += between(v, 0.03f, 0.11f) * RATE;
        }
    v->next[1] -= n;
    EVENTS(0, 9 - 8 * v->b, n)
    v->n[0] = 3 + (int)(uni(v) * 12), v->next[1] = at, v->z[8] = between(v, 220, 620), v->z[9] = white(v) * 0.8f;
    tones(v, n);
}

static void drips(struct voice *v, int n) {  // a cave; a: how often, b: how large the drops are
    wash(v, n, v->z, 240, 40, 0.05f);
    EVENTS(0, 1.7f - 1.5f * v->a, n) {
        float hz = between(v, 700, 1900) * (1.25f - 0.6f * v->b), p = white(v) * 0.9f, e = between(v, 0.35f, 1);
        ping(v, at, hz * 2.3f, 0.002f, 0.12f * e, p);
        glide(v, at, hz, between(v, 1.15f, 1.5f), between(v, 0.03f, 0.09f), 0.5f * e, p);
        if (uni(v) < 0.4f) glide(v, at, hz * 1.4f, 1.3f, 0.03f, 0.25f * e, p);
    }
    tones(v, n);
}

// ---- animals ------------------------------------------------------------------------------------
enum { B_BLACK, B_TIT, B_SPARROW, B_WREN, B_ROBIN, B_DOVE, B_CUCKOO, B_WOODPECKER, B_OWL, B_GULL, B_WHALE, B_ROOSTER };

static void note(struct bird *b, float f0, float f1, float len, float amp) {
    b->f0 = f0;
    b->f1 = f1;
    b->len = len;
    b->amp = amp;
    b->t = 0;
    b->phase = 1;
}

static void rest(struct bird *b, float len) {
    b->len = len;
    b->t = 0;
    b->phase = 0;
}

static void sing(struct voice *v, struct bird *b, float often) {  // what comes next: a note or silence
    int s = b->step++;
    float o = 1.6f - 1.2f * often;
    b->rate = b->depth = b->harm = 0;
    if (s >= b->steps * 2) {  // the song is over
        b->step = 0;
        static const float PAUSE[] = { 4.5f, 4, 5, 6, 5, 16, 22, 17, 13, 6, 5, 30 };
        rest(b, s == 1000 ? 0.1f : PAUSE[b->kind] * o * between(v, 0.4f, 1.6f));
        b->steps = b->kind == B_BLACK ? 6 + uni(v) * 7
            : b->kind == B_TIT        ? 2 * (2 + (int)(uni(v) * 4))
            : b->kind == B_SPARROW    ? 3 + uni(v) * 9
            : b->kind == B_WREN       ? 1 + uni(v) * 2
            : b->kind == B_ROBIN      ? 7 + uni(v) * 9
            : b->kind == B_DOVE       ? 5 * (2 + (int)(uni(v) * 2))
            : b->kind == B_CUCKOO     ? 2 * (3 + (int)(uni(v) * 6))
            : b->kind == B_WOODPECKER ? 13 + uni(v) * 8
            : b->kind == B_OWL        ? 4
            : b->kind == B_GULL       ? 3 + uni(v) * 5
            : b->kind == B_ROOSTER    ? 4
                                      : 1 + uni(v) * 2;
        b->harm = between(v, 0, 1);  // the mood of this song
        b->f0 = 0;
        return;
    }
    int k = s / 2;
    if (s % 2) {  // between two notes
        float g = b->kind == B_BLACK  ? between(v, 0.02f, 0.09f)
            : b->kind == B_TIT        ? 0.045f
            : b->kind == B_SPARROW    ? between(v, 0.2f, 0.7f)
            : b->kind == B_WREN       ? 0.12f
            : b->kind == B_ROBIN      ? between(v, 0.02f, 0.12f)
            : b->kind == B_DOVE       ? (k % 5 == 4 ? 0.7f : 0.09f)
            : b->kind == B_CUCKOO     ? (k % 2 ? 0.75f : 0.11f)
            : b->kind == B_WOODPECKER ? 0.045f
            : b->kind == B_OWL        ? (k == 0 ? between(v, 1, 1.7f) : 0.09f)
            : b->kind == B_GULL       ? between(v, 0.06f, 0.16f)
            : b->kind == B_ROOSTER    ? 0.05f
                                      : between(v, 0.8f, 2.4f);
        rest(b, g);
        return;
    }
    switch (b->kind) {
    case B_BLACK: {
        static const float N[] = { 1650, 1850, 2080, 2350, 2620, 2950 };
        if (k >= b->steps - 3 && b->steps > 8)
            note(b, between(v, 4200, 6300), between(v, 3800, 6800), between(v, 0.03f, 0.05f),
                0.22f);  // the scratchy end
        else {
            float f = N[(int)(uni(v) * 6) % 6];
            note(b, f * between(v, 0.88f, 1.06f), f * between(v, 0.94f, 1.18f), between(v, 0.09f, 0.26f),
                between(v, 0.6f, 1));
            if (uni(v) < 0.25f) b->rate = 24, b->depth = 0.03f;
        }
        break;
    }
    case B_TIT: note(b, k % 2 ? 3350 : 4350, k % 2 ? 3300 : 4250, k % 2 ? 0.12f : 0.08f, 0.6f); break;
    case B_SPARROW:
        note(b, between(v, 4400, 5400), between(v, 2900, 3600), between(v, 0.05f, 0.1f), between(v, 0.3f, 0.6f)),
            b->harm = 0.25f;
        break;
    case B_WREN:
        note(b, 4700, 3700, between(v, 0.8f, 1.7f), 0.45f), b->rate = between(v, 15, 25), b->depth = 0.17f;
        break;
    case B_ROBIN: {
        float f = between(v, 2700, 5600);
        note(b, f, f * between(v, 0.7f, 1.4f), between(v, 0.04f, 0.17f), between(v, 0.25f, 0.6f));
        break;
    }
    case B_DOVE: {
        static const float F[] = { 415, 455, 432, 405, 412 }, D[] = { 0.17f, 0.42f, 0.4f, 0.17f, 0.2f };
        note(b, F[k % 5] * 0.96f, F[k % 5], D[k % 5], k % 5 == 1 ? 0.75f : 0.5f), b->harm = 0.12f;
        break;
    }
    case B_CUCKOO: note(b, k % 2 ? 508 : 640, k % 2 ? 498 : 622, k % 2 ? 0.24f : 0.17f, 0.6f), b->harm = 0.08f; break;
    case B_WOODPECKER: {
        float x = k / (float)b->steps;
        ping(v, 0, between(v, 1020, 1130), 0.011f, 0.75f * sinf(PI * (0.15f + 0.75f * x)), (b->r - b->l) * 0.9f);
        ping(v, 0, 480, 0.008f, 0.4f * sinf(PI * (0.15f + 0.75f * x)), (b->r - b->l) * 0.9f);
        rest(b, 0.004f);
        break;
    }
    case B_OWL: {
        static const float F[] = { 372, 352, 366, 362 }, D[] = { 0.42f, 0.13f, 0.17f, 0.8f };
        note(b, F[k % 4], F[k % 4] * (k == 3 ? 0.94f : 1), D[k % 4], 0.8f), b->harm = 0.1f;
        if (k == 3) b->rate = 8.5f, b->depth = 0.012f;
        break;
    }
    case B_GULL:
        note(b, between(v, 1350, 1700) * (1 - 0.03f * k), between(v, 900, 1100), between(v, 0.2f, 0.36f), 0.45f),
            b->harm = 0.9f;
        break;
    case B_WHALE: {
        float f = between(v, 110, 420);
        note(
            b, f, f * (uni(v) < 0.5f ? between(v, 1.3f, 2.4f) : between(v, 0.45f, 0.8f)), between(v, 1.4f, 3.6f), 0.7f),
            b->harm = 0.45f, b->rate = 5, b->depth = 0.012f;
        break;
    }
    case B_ROOSTER: {
        static const float F[][2] = { { 480, 640 }, { 700, 720 }, { 760, 880 }, { 900, 520 } },
                           D[] = { 0.16f, 0.16f, 0.3f, 0.85f };
        note(b, F[k % 4][0], F[k % 4][1], D[k % 4], 0.5f), b->harm = 1.1f;
        break;
    }
    }
}

static void birds_run(struct voice *v, int n, int count, float often) {
    for (int k = 0; k < count; k++) {
        struct bird *b = &v->u.b[k];
        for (int i = 0; i < n; i++) {
            if (b->t >= b->len) sing(v, b, often);
            if (b->phase) {
                float x = b->t / b->len, f = b->f0 * powf(b->f1 / b->f0, x);
                int m = MIN(n - i, 24);  // the pitch changes in small steps
                if (b->depth) f *= 1 + b->depth * sine(b->t * b->rate);
                float e0 = sine(x * 0.5f), x1 = MIN(1, (b->t + m / (float)RATE) / b->len), e1 = sine(x1 * 0.5f),
                      w = f / RATE;
                if (b->kind == B_WREN)
                    e0 *= 0.55f + 0.45f * sine(b->t * b->rate + 0.25f),
                        e1 *= 0.55f + 0.45f * sine((b->t + m / (float)RATE) * b->rate + 0.25f);
                for (int j = 0; j < m; j++, i++) {
                    float y = sine(b->ph);
                    if (b->harm)
                        y += b->harm * (0.6f * sine(b->ph * 2) + 0.4f * sine(b->ph * 3) + 0.22f * sine(b->ph * 4));
                    y *= (e0 + (e1 - e0) * j / m) * b->amp * 0.5f;
                    b->ph += w;
                    if (b->ph >= 1) b->ph -= 1;
                    v->L[i] += y * b->l;
                    v->R[i] += y * b->r;
                }
                i--;
                b->t += m / (float)RATE;
            } else {
                int m = MIN(n - i, 1 + (int)((b->len - b->t) * RATE));
                i += m - 1;
                b->t += m / (float)RATE;
            }
        }
    }
}

static void bird_set(struct voice *v, int k, int kind, float first, float loud) {
    float p = white(v) * 0.85f;
    v->u.b[k] = (struct bird){
        .kind = kind, .step = 1000, .l = sqrtf(0.5f - 0.5f * p) * loud, .r = sqrtf(0.5f + 0.5f * p) * loud
    };
    rest(&v->u.b[k], first);
}

static void birds(struct voice *v, int n) {  // a: how many, b: from the garden into the forest
    static const u8 GARDEN[] = { B_BLACK, B_SPARROW, B_TIT, B_ROBIN, B_WREN, B_SPARROW, B_BLACK, B_TIT },
                    FOREST[] = { B_ROBIN, B_CUCKOO, B_WREN, B_DOVE, B_WOODPECKER, B_BLACK, B_TIT, B_ROBIN };
    if (!v->t || (v->n[1] != (int)(v->b * 3.99f))) {
        v->n[1] = (int)(v->b * 3.99f);
        for (int k = 0; k < 8; k++)
            bird_set(v, k, (k * 3 + 1) % 4 < v->n[1] || v->n[1] == 3 ? FOREST[k] : GARDEN[k],
                k ? between(v, 0.5f, 6) : 0.3f, between(v, 0.35f, 1));
    }
    v->t++;
    birds_run(v, n, 2 + (int)(v->a * 6.01f), 0.35f + 0.65f * v->a);
    tones(v, n);
}

static void owl(struct voice *v, int n) {  // a: how often, b: a second one answers
    if (!v->t) bird_set(v, 0, B_OWL, 1, 1), bird_set(v, 1, B_OWL, 8, 0.45f);
    v->t++;
    birds_run(v, n, 1 + (v->b > 0.25f), v->a);
}

static void gulls(struct voice *v, int n) {
    if (!v->t)
        for (int k = 0; k < 5; k++) bird_set(v, k, B_GULL, 0.5f + k * 2.1f, between(v, 0.3f, 1));
    v->t++;
    birds_run(v, n, 1 + (int)(v->a * 4.01f), 0.3f + 0.6f * v->b);
}

static void whales(struct voice *v, int n) {
    if (!v->t)
        for (int k = 0; k < 3; k++) bird_set(v, k, B_WHALE, 0.5f + k * 4, 1 - 0.3f * k);
    v->t++;
    birds_run(v, n, 1 + (int)(v->b * 2.01f), v->a);
}

static void farm(struct voice *v, int n) {  // hens and now and then a rooster
    if (!v->t) bird_set(v, 0, B_ROOSTER, 3, 0.8f), bird_set(v, 1, B_SPARROW, 1, 0.3f), bird_set(v, 2, B_DOVE, 6, 0.4f);
    v->t++;
    birds_run(v, n, 3, v->a);
    EVENTS(0, 2.2f - 1.8f * v->b, n) {  // cluck
        float p = white(v) * 0.7f, f = between(v, 520, 760);
        for (int i = 0, k = 2 + uni(v) * 4; i < k && at + i * 60 < n; i++)
            glide(v, at, f, 0.72f, 0.07f, 0.16f, p), ping(v, at, f * 2.4f, 0.012f, 0.05f, p);
    }
    tones(v, n);
}

static void crickets(struct voice *v, int n) {  // a: how many, b: how warm the night is
    int count = 2 + (int)(v->a * 6.01f);
    for (int k = 0; k < count; k++) {
        struct bird *b = &v->u.b[k];
        if (!b->f0) {
            float p = k ? white(v) * 0.9f : 0.2f, loud = k ? between(v, 0.2f, 0.75f) : 0.8f;
            *b = (struct bird){ .f0 = between(v, 4100, 5000),
                .rate = between(v, 27, 33),
                .steps = 3 + (int)(uni(v) * 2),
                .l = sqrtf(0.5f - 0.5f * p) * loud,
                .r = sqrtf(0.5f + 0.5f * p) * loud,
                .len = between(v, 0.5f, 0.7f) };
            b->t = uni(v) * b->len;
        }
        float w = b->f0 / RATE, rate = b->rate * (0.85f + 0.35f * v->b), dt = (0.7f + 0.75f * v->b) / RATE;
        for (int i = 0; i < n; i++) {
            float at = b->t * rate;
            b->t += dt;
            if (b->t > b->len) b->t -= b->len, b->len = clampf(b->len + white(v) * 0.04f, 0.42f, 0.85f);
            if (at >= b->steps) {
                i += 15;  // silence between two rows
                b->t += 15 * dt;
                continue;
            }
            float e = sine((at - floorf(at)) * 0.5f), y = sine(b->ph) * e * e * 0.30f;
            b->ph += w;
            if (b->ph >= 1) b->ph -= 1;
            v->L[i] += y * b->l;
            v->R[i] += y * b->r;
        }
    }
    // tree crickets far away: one long high sound
    struct bird *b = &v->u.b[0];
    float g = 0.013f * (0.4f + v->a) * (0.3f + 1.4f * wander(&v->s[0], v, 6, n));
    for (int i = 0; i < n; i++) {
        b->depth += 2950.0f / RATE;
        b->harm += 43.0f / RATE;
        if (b->depth >= 1) b->depth -= 1;
        if (b->harm >= 1) b->harm -= 1;
        float y = sine(b->depth) * (0.6f + 0.4f * sine(b->harm)) * g;
        v->L[i] += y;
        v->R[i] += y;
    }
}

static void cicadas(struct voice *v, int n) {  // a: how many, b: how they swell
    for (int k = 0; k < 2; k++) {
        float s = wander(&v->s[k], v, 5, n), g = (0.25f + 0.55f * v->a) * (1 - v->b + v->b * 1.7f * s * s),
              rate = (k ? 118 : 131) / (float)RATE;
        struct co c = co(k ? 5600 : 4900, 3.2f);
        for (int i = 0; i < n; i++) {
            v->z[k] += rate;
            if (v->z[k] >= 1) v->z[k] -= 1;
            v->z[k + 2] += (g - v->z[k + 2]) * 0.001f;
            float y = band(&v->f[k], &c, white(v)) * (0.35f + 0.65f * fabsf(sine(v->z[k]))) * v->z[k + 2] * 1.1f;
            v->L[i] += y * (k ? 0.45f : 0.9f);
            v->R[i] += y * (k ? 0.9f : 0.45f);
        }
    }
}

static void frogs(struct voice *v, int n) {  // a: how many, b: how small
    int count = 1 + (int)(v->a * 5.01f);
    float hi = 0.75f + 0.8f * v->b;
    for (int k = 0; k < count; k++) {
        struct bird *b = &v->u.b[k];
        if (!b->f0) {
            float p = white(v) * 0.9f, loud = k ? between(v, 0.3f, 0.9f) : 0.9f;
            *b = (struct bird){ .f0 = between(v, 480, 820),
                .f1 = between(v, 55, 88),
                .l = sqrtf(0.5f - 0.5f * p) * loud,
                .r = sqrtf(0.5f + 0.5f * p) * loud };
            rest(b, between(v, 0.2f, 4));
        }
        struct co c1 = co(b->f0 * hi, 7), c2 = co(b->f0 * hi * 2.35f, 9);
        for (int i = 0; i < n; i++) {
            if (b->t >= b->len) {
                if (b->phase) rest(b, --b->steps > 0 ? between(v, 0.12f, 0.24f) : between(v, 1, 8 - 5 * v->a));
                else {
                    if (b->steps <= 0) b->steps = 2 + uni(v) * 4;
                    b->phase = 1, b->t = 0, b->len = between(v, 0.24f, 0.42f), b->amp = between(v, 0.7f, 1);
                }
            }
            float x = 0;
            if (b->phase) {
                float p = b->t / b->len;
                b->ph += b->f1 * (0.85f + 0.4f * p) * hi / RATE;
                if (b->ph >= 1) b->ph -= 1, x = 26 * sine(p * 0.5f) * b->amp;
            }
            b->t += 1.0f / RATE;
            float y = band(&v->f[k * 2], &c1, x) + 0.4f * band(&v->f[k * 2 + 1], &c2, x);
            v->L[i] += y * b->l;
            v->R[i] += y * b->r;
        }
    }
}

static void cat(struct voice *v, int n) {  // a: how close, b: how small the cat is
    float hz = 23 + 7 * v->b;
    struct co c1 = co(180 + 120 * v->b, 1.1f), c2 = co(560 + 260 * v->b, 1.4f);
    for (int i = 0; i < n; i++) {
        v->t += 1.0 / RATE;
        float p = fmodf((float)v->t, 2.75f), out = p > 1.42f,
              e = out ? sine((p - 1.42f) / 1.33f * 0.5f) : sine(p / 1.36f * 0.5f) * (p < 1.36f);
        e = MAX(e, 0);
        v->z[0] += hz * (out ? 0.92f : 1.06f) / RATE;
        if (v->z[0] >= 1) v->z[0] -= 1, v->z[2] = between(v, 0.8f, 1.1f);
        float pulse = expf(-7 * v->z[0]) * v->z[2] * sqrtf(e),
              x = white(v) * pulse + (v->z[0] < 0.004f ? pulse * 1.6f : 0);
        float y = band(&v->f[0], &c1, x) * 2.3f + band(&v->f[1], &c2, x) * (0.5f + 0.9f * v->a) +
            white(v) * e * 0.012f * v->a;
        v->L[i] += y;
        v->R[i] += y * 0.94f;
    }
}

// ---- fire, home, machines -----------------------------------------------------------------------
static void fire(struct voice *v, int n) {  // a: size, b: crackling
    float s = wander(&v->s[0], v, 1.8f, n), f = pole(13);
    wash(v, n, v->z, 105 + 80 * v->a, 28, (0.35f + 0.85f * v->a) * (0.7f + 0.6f * s));  // the draught
    struct co c = co(420 + 240 * s, 0.8f);
    float g = 0.12f + 0.26f * v->a, h = pole(4200);
    for (int i = 0; i < n; i++) {
        float l = white(v), r = white(v);
        v->z[4] += (white(v) * 5 - v->z[4]) * f;  // flicker
        v->z[5] += (white(v) * 5 - v->z[5]) * f;
        v->z[6] += (l - v->z[6]) * h;
        v->z[7] += (r - v->z[7]) * h;
        v->L[i] += band(&v->f[0], &c, l) * g * v->z[4] * v->z[4] * 6 + (l - v->z[6]) * 0.012f;
        v->R[i] += band(&v->f[1], &c, r) * g * v->z[5] * v->z[5] * 6 + (r - v->z[7]) * 0.012f;
    }
    v->z[8] *= 0.985f;  // one crack often brings others
    EVENTS(0, 1 / (0.6f + 13 * v->b * v->b + 5 * v->b + v->z[8]), n) {
        float e = uni(v), big = e * e * e, p = white(v) * 0.6f;
        v->z[8] = MIN(v->z[8] + 9 * big + 2, 34);
        for (int i = 0, k = 2 + (int)(4 * uni(v)); i < k; i++)
            ping(v, MIN(n - 1, at + (int)(uni(v) * 90)), between(v, 900, 6200), between(v, 0.0006f, 0.0032f),
                0.10f + 0.55f * big, p + white(v) * 0.1f);
        if (big > 0.45f) ping(v, at, between(v, 260, 620), between(v, 0.006f, 0.016f), 0.5f * big, p);
    }
    tones(v, n);
}

static void clock_(struct voice *v, int n) {  // a: from a watch to a grandfather clock, b: the room
    float period = 0.25f + 0.75f * smooth(v->a * 1.2f), size = v->a;
    if (v->next[0] <= 0 && !v->t) v->next[0] = 100;
    v->t++;
    while (v->next[0] < n) {
        int at = MAX(0, (int)v->next[0]), odd = v->n[0]++ & 1;
        float f = (3600 - 2300 * size) * (odd ? 0.86f : 1), g = 0.5f + 0.25f * (odd ? 0 : 1);
        ping(v, at, f, 0.0025f + 0.004f * size, g, 0);
        ping(v, at, f * 1.47f, 0.0016f, g * 0.6f, 0);
        ping(v, at, 420 - 220 * size, 0.004f + 0.02f * size, g * (0.2f + 0.8f * size), 0);
        ping(v, MIN(n - 1, at + 150), f * 0.7f, 0.002f, g * 0.35f, 0);
        v->next[0] += period * RATE;
    }
    v->next[0] -= n;
    tones(v, n);
}

static void typing(struct voice *v, int n) {  // a: how fast, b: from soft to clicking
    float key = 0.21f - 0.13f * v->a;
    while (v->next[0] < n) {
        int at = MAX(0, (int)v->next[0]);
        bool space = v->n[0] <= 0;
        if (space) v->n[0] = 2 + (int)(uni(v) * uni(v) * 12);
        else v->n[0]--;
        float p = space ? 0 : white(v) * 0.35f, g = between(v, 0.6f, 1) * 0.55f,
              d = space ? 0.6f : between(v, 0.85f, 1.15f);
        ping(v, at, (230 + 120 * v->b) * d, 0.007f, g * 0.5f, p);
        ping(v, at, (900 + 900 * v->b) * d, 0.0035f, g * 0.6f, p);
        for (int i = 0; i < 2; i++) ping(v, at, between(v, 2400, 5200) * d, 0.0011f, g * (0.10f + 0.55f * v->b), p);
        v->next[1] = at + between(v, 0.055f, 0.09f) * RATE;  // the key comes up again
        v->z[0] = p, v->z[1] = d;
        v->next[0] +=
            key * between(v, 0.6f, 1.5f) * RATE + (space && uni(v) < 0.22f ? between(v, 0.4f, 2.8f) * RATE : 0);
    }
    if (v->next[1] >= 0 && v->next[1] < n) {
        ping(v, (int)v->next[1], 1500 * v->z[1], 0.0022f, 0.10f + 0.10f * v->b, v->z[0]);
        ping(v, (int)v->next[1], 340 * v->z[1], 0.005f, 0.12f, v->z[0]);
        v->next[1] = -1;
    }
    v->next[0] -= n;
    if (v->next[1] >= 0) v->next[1] -= n;
    tones(v, n);
}

static void fan(struct voice *v, int n) {  // a: speed, b: humming
    wash(v, n, v->z, 420 + 700 * v->a, 60, 0.42f + 0.2f * v->a);
    float w = (52 + 58 * v->a) / RATE, h = 0.008f + 0.055f * v->b;
    for (int i = 0; i < n; i++) {
        v->z[8] += w;
        v->z[9] += w * 0.0935f;
        if (v->z[8] >= 1) v->z[8] -= 1;
        if (v->z[9] >= 1) v->z[9] -= 1;
        float m = 1 + 0.07f * sine(v->z[9]),
              y = (sine(v->z[8]) + 0.5f * sine(2 * v->z[8]) + 0.22f * sine(3 * v->z[8])) * h;
        v->L[i] = v->L[i] * m + y;
        v->R[i] = v->R[i] * m + y;
    }
}

static void washing(struct voice *v, int n) {  // a: how fast the drum turns, b: water
    v->t += n / (double)RATE;
    float p = fmodf((float)v->t, 16), run = smooth(p) * smooth(13.4f - p), w = (0.55f + 0.5f * v->a);
    for (int i = 0; i < n; i++) {
        v->z[8] += 100.0f / RATE;
        v->z[9] += w / RATE;
        if (v->z[8] >= 1) v->z[8] -= 1;
        if (v->z[9] >= 1) {
            v->z[9] -= 1;
            if (run > 0.3f) ping(v, i, between(v, 70, 105), 0.05f, 0.28f * run, white(v) * 0.3f);
        }
        v->z[10] += (run - v->z[10]) * 0.0003f;
        float s = MAX(0, sine(v->z[9])), l = white(v), r = white(v), a = 0.10f, e = v->z[10];
        v->z[0] += (l - v->z[0]) * a;
        v->z[1] += (r - v->z[1]) * a;
        v->z[2] += (v->z[0] - v->z[2]) * 0.02f;
        v->z[3] += (v->z[1] - v->z[3]) * 0.02f;
        float hum = (sine(v->z[8]) * 0.7f + sine(2 * v->z[8]) * 0.35f) * 0.085f * e,
              g = (0.12f + 0.75f * v->b * s * s) * e + 0.02f;
        v->L[i] += (v->z[0] - v->z[2]) * g + hum;
        v->R[i] += (v->z[1] - v->z[3]) * g + hum;
    }
    tones(v, n);
}

static void train(struct voice *v, int n) {  // a: speed, b: outside at the window
    float speed = 13 + 20 * v->a, joint = 25 / speed, s = wander(&v->s[0], v, 5, n);
    wash(v, n, v->z, 190 + 170 * v->b + 60 * s, 30, 0.75f + 0.35f * v->a);
    wash(v, n, v->z + 4, 1500 + 2500 * v->b, 420, 0.035f + 0.10f * v->b);
    float w = 47 * speed / 22 / RATE;
    for (int i = 0; i < n; i++) {
        v->z[8] += w;
        if (v->z[8] >= 1) v->z[8] -= 1;
        float y = (sine(v->z[8]) + 0.4f * sine(3 * v->z[8])) * 0.035f;
        v->L[i] += y;
        v->R[i] += y;
    }
    static const float AT[] = { 0, 0.105f, 0.60f, 0.705f };  // the axles of two bogies over one joint
    while (v->next[0] < n) {
        int at = MAX(0, (int)v->next[0]), k = v->n[0]++ & 3;
        float g = between(v, 0.75f, 1) * (k & 1 ? 0.8f : 1), p = k < 2 ? -0.25f : 0.25f;
        ping(v, at, 74, 0.05f, 0.62f * g, p);
        ping(v, at, 128, 0.03f, 0.42f * g, p);
        ping(v, at, between(v, 560, 640), 0.012f, (0.16f + 0.20f * v->b) * g, p);
        ping(v, at, between(v, 1350, 1600), 0.007f, (0.07f + 0.16f * v->b) * g, p);
        ping(v, at, between(v, 2700, 3100), 0.004f, (0.02f + 0.10f * v->b) * g, p);
        v->next[0] += (k == 3 ? 1 - AT[3] : AT[k + 1] - AT[k]) * joint * RATE;
    }
    v->next[0] -= n;
    tones(v, n);
}

static void plane(struct voice *v, int n) {  // a: engines, b: air
    float s = wander(&v->s[0], v, 7, n);
    wash(v, n, v->z, 300 + 60 * s, 30, 1.05f);
    wash(v, n, v->z + 4, 5200, 700, 0.03f + 0.11f * v->b);
    for (int i = 0; i < n; i++) {
        v->z[8] += 97.0f / RATE;
        v->z[9] += 97.38f / RATE;
        for (int k = 8; k < 10; k++)
            if (v->z[k] >= 1) v->z[k] -= 1;
        float y = (sine(v->z[8]) + 0.45f * sine(v->z[9]) + 0.4f * sine(2 * v->z[8]) + 0.2f * sine(2 * v->z[9])) *
            0.06f * v->a;
        v->L[i] += y;
        v->R[i] += y;
    }
}

static void city(struct voice *v, int n) {  // a: traffic, b: how high up the window is
    wash(v, n, v->z, 210 - 80 * v->b, 35, 0.55f + 0.2f * v->b);
    wash(v, n, v->z + 4, 1400, 300, 0.02f);
    EVENTS(0, 12 - 10 * v->a, n) {
        for (int k = 0; k < 4; k++) {
            struct bird *c = &v->u.b[k];
            if (c->phase) continue;
            float dir = uni(v) < 0.5f ? -1 : 1;
            *c = (struct bird){ .phase = 1,
                .len = between(v, 4, 8.5f),
                .f0 = between(v, 500, 950),
                .amp = between(v, 0.35f, 1),
                .l = -dir,
                .r = dir };
            break;
        }
    }
    for (int k = 0; k < 4; k++) {
        struct bird *c = &v->u.b[k];
        if (!c->phase) continue;
        float x = c->t / c->len, u = (x - 0.5f) * 5, e = expf(-u * u * 1.1f), p = clampf(u * 0.55f, -1, 1) * c->r,
              f = c->f0 * (1.12f - 0.24f * smooth(x * 3 - 1)) * (1 - 0.45f * v->b);
        struct co c1 = co(f, 0.8f), c2 = co(110, 1.2f);
        float g = e * c->amp * (0.75f - 0.3f * v->b), gl = sqrtf(0.5f - 0.5f * p), gr = sqrtf(0.5f + 0.5f * p);
        for (int i = 0; i < n; i++) {
            float w = white(v);
            c->ph += (g - c->ph) * 0.002f;
            float y = (band(&v->f[k * 2], &c1, w) * 1.1f + band(&v->f[k * 2 + 1], &c2, w) * 1.6f) * c->ph;
            v->L[i] += y * gl;
            v->R[i] += y * gr;
        }
        c->t += n / (float)RATE;
        if (c->t >= c->len) c->phase = 0, c->ph = 0;
    }
}

static void ride(struct voice *v, int n) {  // in a car at night; a: speed, b: the road
    float s = wander(&v->s[0], v, 6, n);
    wash(v, n, v->z, 170 + 160 * v->a + 40 * s, 28, 1.0f);
    wash(v, n, v->z + 4, 1500 + 900 * v->b, 420, 0.05f + 0.13f * v->b);
    float w = (30 + 22 * v->a + 2 * s) / RATE;
    for (int i = 0; i < n; i++) {
        v->z[8] += w;
        if (v->z[8] >= 1) v->z[8] -= 1;
        float y = (sine(2 * v->z[8]) + 0.5f * sine(3 * v->z[8] + 0.2f) + 0.3f * sine(4 * v->z[8])) * 0.05f;
        v->L[i] += y;
        v->R[i] += y;
    }
    EVENTS(0, 3.4f - 1.9f * v->a, n) {  // joints in the road
        float g = between(v, 0.12f, 0.5f) * (0.4f + 0.6f * v->b);
        ping(v, at, 62, 0.035f, g, 0);
        ping(v, MIN(n - 1, at + 200), 95, 0.02f, g * 0.6f, 0.1f);
    }
    tones(v, n);
}

static void boat(struct voice *v, int n) {  // a: swell, b: creaking wood
    for (int k = 0; k < 2; k++) {           // water against the planks
        float g = gust(v, n, k * 2, 1.6f), a = pole(500 + 900 * g), h = pole(150), e = (0.08f + 0.5f * v->a) * g;
        for (int i = 0; i < n; i++) {
            float w = white(v), *z = v->z + k * 3;
            z[2] += (e - z[2]) * 0.001f;
            z[0] += (w - z[0]) * a;
            z[1] += (z[0] - z[1]) * h;
            float y = (z[0] - z[1]) * z[2] * 1.7f;
            v->L[i] += y * (k ? 0.35f : 1);
            v->R[i] += y * (k ? 1 : 0.35f);
        }
    }
    EVENTS(0, 0.14f / (0.2f + v->a), n)
    glide(v, at, between(v, 300, 1100), between(v, 1.05f, 1.5f), between(v, 0.03f, 0.08f), 0.13f * uni(v),
        white(v) * 0.9f);
    EVENTS(1, 5.5f - 3 * v->a, n) ping(v, at, between(v, 80, 120), 0.05f, 0.35f * uni(v), white(v) * 0.5f);
    // a creak sticks and slips: pulses whose rate glides
    struct bird *b = &v->u.b[0];
    struct co c1 = co(620, 6), c2 = co(1180, 8);
    if (!b->phase) {
        b->t -= n / (float)RATE;
        if (b->t <= 0)
            b->phase = 1, b->t = 0, b->len = between(v, 0.5f, 1.4f), b->f0 = between(v, 18, 30),
            b->f1 = between(v, 45, 95), b->amp = between(v, 0.4f, 1);
    }
    for (int i = 0; i < n; i++) {
        float x = 0;
        if (b->phase) {
            float p = b->t / b->len;
            b->ph += (b->f0 + (b->f1 - b->f0) * sine(p * 0.5f)) / RATE;
            if (b->ph >= 1) b->ph -= 1, x = sine(p * 0.5f) * b->amp * between(v, 26, 66) * v->b;
            b->t += 1.0f / RATE;
            if (b->t >= b->len) b->phase = 0, b->t = between(v, 1.5f, 7);
        }
        float y = band(&v->f[0], &c1, x) + 0.6f * band(&v->f[1], &c2, x);
        v->L[i] += y * 0.8f;
        v->R[i] += y * 0.6f;
    }
    tones(v, n);
}

static void cafe(struct voice *v, int n) {  // a: how full, b: cups and spoons
    static const float V[][3] = { { 750, 1250, 2600 }, { 530, 1850, 2500 }, { 300, 2250, 3000 }, { 480, 850, 2400 },
        { 330, 800, 2250 }, { 500, 1450, 2500 }, { 640, 1700, 2450 } };
    int count = 3 + (int)(v->a * 7.01f);
    wash(v, n, v->z, 700, 120, 0.03f + 0.05f * v->a);
    float loud = 0.72f / sqrtf(count);
    for (int k = 0; k < count; k++) {
        struct talker *t = &v->u.k[k];
        if (!t->f0) {
            float p = white(v) * 0.95f, g = between(v, 0.35f, 1);
            *t = (struct talker){ .f0 = uni(v) < 0.5f ? between(v, 95, 135) : between(v, 170, 235),
                .l = sqrtf(0.5f - 0.5f * p) * g,
                .r = sqrtf(0.5f + 0.5f * p) * g };
            t->F[0] = 500, t->F[1] = 1450, t->F[2] = 2500, t->bend = t->f0to = 1;
            t->len = between(v, 0.1f, 2), t->left = 0;
        }
        if (t->t >= t->len) {  // the next syllable, or a breath
            t->t = 0;
            if (t->left-- > 0) {
                const float *w = V[(int)(uni(v) * 7) % 7];
                t->len = between(v, 0.11f, 0.27f);
                t->amp = between(v, 0.45f, 1);
                t->hiss = uni(v) < 0.45f ? between(v, 0.1f, 0.4f) : 0;
                t->f0to = between(v, 0.84f, 1.28f) * (t->left < 2 ? 0.86f : 1);
                for (int i = 0; i < 3; i++) t->to[i] = w[i] * (t->f0 > 150 ? 1.13f : 1);
            } else t->left = 4 + uni(v) * 12, t->amp = 0, t->hiss = 0, t->len = between(v, 0.3f, 3.6f - 2.4f * v->a);
        }
        for (int i = 0; i < 3; i++) t->F[i] += (t->to[i] - t->F[i]) * 0.16f;
        struct co c[3] = { co(MAX(t->F[0], 200), 5), co(MAX(t->F[1], 400), 8), co(MAX(t->F[2], 800), 9) };
        t->bend += (t->f0to - t->bend) * 0.13f;
        float w = t->f0 * t->bend / RATE, dw = w * 0.012f * sine(t->t * 5.5f) / n;
        for (int i = 0; i < n; i++) {
            float p = t->t / t->len, e = t->amp * sine(MIN(p, 1) * 0.5f);
            t->ph += w += dw;
            if (t->ph >= 1) t->ph -= 1;
            float x = (2 * t->ph - 1) * e * 0.55f, h = p < 0.28f ? white(v) * t->hiss * sine(p / 0.56f) : 0;
            float y = band(&t->f[0], &c[0], x) + 1.3f * band(&t->f[1], &c[1], x + h * 0.4f) +
                1.2f * band(&t->f[2], &c[2], x + h * 0.8f);
            t->t += 1.0f / RATE;
            v->L[i] += y * t->l * loud;
            v->R[i] += y * t->r * loud;
        }
    }
    EVENTS(0, 3.6f - 3.2f * v->b, n) {  // porcelain
        float f = between(v, 2100, 3700), p = white(v) * 0.9f, g = (0.02f + 0.12f * uni(v) * uni(v)) * (0.3f + v->b);
        ping(v, at, f, 0.05f, g, p), ping(v, at, f * 1.72f, 0.03f, g * 0.7f, p),
            ping(v, at, f * 2.61f, 0.018f, g * 0.45f, p);
        if (uni(v) < 0.5f) ping(v, MIN(n - 1, at + 300), f * 1.04f, 0.03f, g * 0.6f, p);
    }
    tones(v, n);
}

static void steps(struct voice *v, int n) {  // a: how fast, b: from snow to gravel
    float pace = 0.72f - 0.28f * v->a;
    while (v->next[0] < n) {
        v->n[0]++;
        v->next[0] += pace * between(v, 0.95f, 1.05f) * RATE;
        v->z[0] = 1, v->z[1] = 0;  // heel, then toe
    }
    v->next[0] -= n;
    float side = v->n[0] & 1 ? 0.22f : -0.22f, t = v->z[1];
    if (v->z[0] > 0) {
        float e = t < 0.09f ? sine(t / 0.18f) : t < 0.13f ? 0.12f : t < 0.27f ? 0.75f * sine((t - 0.13f) / 0.28f) : 0;
        for (int i = 0, k = (int)(e * (5 + 9 * v->b) + uni(v)); i < k && e > 0; i++) {
            float f = v->b < 0.4f ? between(v, 500, 1900) : between(v, 1300, 5600);
            ping(v, (int)(uni(v) * n), f, between(v, 0.001f, 0.0035f), e * (0.10f + 0.28f * uni(v) * uni(v)),
                side + white(v) * 0.15f);
        }
        wash(v, n, v->z + 4, 1300 + 1800 * v->b, 260, e * 0.28f);
        if (t == 0) ping(v, 0, 85, 0.03f, 0.3f, side);
        v->z[1] += n / (float)RATE;
        if (v->z[1] > 0.3f) v->z[0] = 0;
    }
    tones(v, n);
}

static void heart(struct voice *v, int n) {  // a: how fast, b: how deep
    float beat = 60 / (46 + 38 * v->a);
    if (v->next[0] <= 0 && !v->n[0]) v->next[0] = 200;
    while (v->next[0] < n) {
        bool dub = v->n[0]++ & 1;
        float f = (dub ? 82 : 66) * (1.15f - 0.35f * v->b), g = dub ? 0.55f : 0.85f;
        glide(v, MAX(0, (int)v->next[0]), f, 0.62f, dub ? 0.15f : 0.2f, g, 0);
        ping(v, MAX(0, (int)v->next[0]), f * 2.4f, 0.012f, g * 0.16f, 0);
        v->next[0] += (dub ? beat - 0.31f : 0.31f) * RATE;
    }
    v->next[0] -= n;
    tones(v, n);
}

// ---- quiet music --------------------------------------------------------------------------------
static float key_of(int step) {  // steps of a pentatonic scale above A2
    static const float K[] = { 0, 2, 4, 7, 9 };
    int o = floorf(step / 5.0f);
    return 110 * powf(2, o + K[step - o * 5] / 12);
}

static void chimes(struct voice *v, int n) {  // a: wind, b: from metal to bamboo
    float g = gust(v, n, 0, 3.5f);
    EVENTS(0, 0.09f + 2.6f * (1 - g) * (1.15f - v->a) + 0.5f * (1 - v->a), n) {
        if (uni(v) > g + 0.15f) continue;
        int k = 10 + (int)(uni(v) * 6);
        float f = key_of(k) * (1 - 0.45f * v->b), p = (k - 12.5f) * 0.22f, e = between(v, 0.12f, 0.45f),
              d = v->b < 0.5f ? 1.9f * (1 - v->b * 1.7f) : 0.12f - 0.06f * v->b;
        ping(v, at, f, d, e * 0.5f, p), ping(v, at, f * 2.76f, d * 0.55f, e * 0.28f, p),
            ping(v, at, f * 5.4f, d * 0.22f, e * 0.13f, p);
    }
    tones(v, n);
}

static void bowls(struct voice *v, int n) {  // a: how often, b: how high
    if (!v->t) v->next[0] = 2000;
    v->t++;
    while (v->next[0] < n) {
        static const int S[] = { 0, 2, 3, 5 };
        int at = MAX(0, (int)v->next[0]);
        float f = key_of(S[(int)(uni(v) * 4) % 4]) * (0.9f + 1.1f * v->b), p = white(v) * 0.4f,
              g = between(v, 0.28f, 0.42f);
        static const float M[] = { 1, 2.71f, 5.15f, 8.4f }, G[] = { 0.5f, 0.32f, 0.11f, 0.04f },
                           D[] = { 5.5f, 3.2f, 1.5f, 0.6f };
        for (int i = 0; i < 4; i++)
            ping(v, at, f * M[i] - 0.35f - 0.2f * i, D[i], g * G[i], p - 0.2f),
                ping(v, at, f * M[i] + 0.35f + 0.2f * i, D[i], g * G[i], p + 0.2f);
        v->next[0] += between(v, 0.7f, 1.4f) * (17 - 12 * v->a) * RATE;
    }
    v->next[0] -= n;
    tones(v, n);
}

static void pads(struct voice *v, int n) {  // a: brightness, b: movement
    static const i8 C[][4] = { { 0, 7, 16, 23 }, { -3, 4, 12, 19 }, { -7, 5, 9, 16 }, { -5, 2, 11, 14 },
        { 0, 4, 11, 19 }, { -8, 4, 7, 14 } };
    v->t += n / (double)RATE;
    if (v->t > v->next[2]) {
        v->next[2] = v->t + between(v, 11, 17);
        v->n[1] ^= 4;
        v->n[0] = (v->n[0] + 1 + (int)(uni(v) * 4)) % 6;
        for (int k = 0; k < 4; k++)
            v->u.b[v->n[1] + k].f0 = 130.81f * powf(2, C[v->n[0]][k] / 12.0f), v->u.b[v->n[1] + k].l = 0.4f + 0.2f * k,
                             v->u.b[v->n[1] + k].r = 1 - 0.2f * k;
    }
    float up = 1 - expf(-n / (RATE * 3.2f));
    for (int k = 0; k < 8; k++) {
        struct bird *b = &v->u.b[k];
        b->amp += ((k & 4) == v->n[1] ? 1 - b->amp : -b->amp) * up;
        if (b->amp < 0.001f || !b->f0) continue;
        float m = wander(&v->s[k], v, 2.8f, n), g = b->amp * (0.55f + 0.45f * (1 - v->b + v->b * 1.6f * m)) * 0.075f,
              h2 = 0.42f + 0.2f * v->a, h3 = 0.32f * v->a, h5 = 0.18f * v->a * m;
        float w = b->f0 / RATE, w2 = w * 1.0028f;
        for (int i = 0; i < n; i++) {
            b->ph += w;
            b->t += w2;
            if (b->ph >= 1) b->ph -= 1;
            if (b->t >= 1) b->t -= 1;
            b->depth += (g - b->depth) * 0.001f;
            float x = sine(b->ph) + h2 * sine(2 * b->ph) + h3 * sine(3 * b->ph) + h5 * sine(5 * b->ph),
                  y = sine(b->t) + h2 * sine(2 * b->t) + h3 * sine(3 * b->t);
            v->L[i] += (x * b->l + y * 0.5f) * b->depth;
            v->R[i] += (y * b->r + x * 0.5f) * b->depth;
        }
    }
}

static void piano(struct voice *v, int n) {  // a: how many notes, b: from bright to thoughtful
    static const i8 MAJ[] = { 0, 2, 4, 7, 9, 12, 14, 16, 19, 21 }, MIN_[] = { 0, 3, 5, 7, 10, 12, 15, 17, 19, 22 };
    const i8 *S = v->b < 0.5f ? MAJ : MIN_;
    float beat = 1.35f - 0.75f * v->a;
    while (v->next[0] < n) {
        int at = MAX(0, (int)v->next[0]), bar = v->n[0]++ % 8;
        static const i8 ROOT[] = { 0, -5, -3, -7 };
        int root = ROOT[v->n[0] / 8 % 4];
        v->n[1] = clampf(v->n[1] + (int)(white(v) * 2.99f), 0, 9);
        bool sound = bar == 0 || uni(v) < 0.45f + 0.35f * v->a;
        for (int hand = 0; hand < 2; hand++) {
            if (hand ? bar % 4 : !sound) continue;
            float f = 261.63f * powf(2, (hand ? root - 12 + (bar == 4 ? 7 : 0) : S[v->n[1]]) / 12.0f),
                  g = (hand ? 0.26f : between(v, 0.14f, 0.3f)), p = hand ? -0.25f : (v->n[1] - 4) * 0.07f,
                  d = 1.5f * powf(261 / f, 0.6f);
            for (int h = 1; h <= 5; h++)
                ping(v, at, f * h * sqrtf(1 + 0.0004f * h * h), d / (0.55f + 0.45f * h), g * powf(h, -1.55f), p);
            ping(v, at, 420, 0.006f, g * 0.12f, p);
        }
        v->next[0] += beat * (uni(v) < 0.25f ? 0.5f : 1) * between(v, 0.97f, 1.03f) * RATE;
    }
    v->next[0] -= n;
    tones(v, n);
}

static void space(struct voice *v, int n) {  // a ship among the stars; a: engines, b: computers
    float m = wander(&v->s[0], v, 9, n);
    wash(v, n, v->z, 130 + 90 * m, 22, 0.8f + 0.5f * v->a);
    struct co c = co(240 + 420 * wander(&v->s[1], v, 11, n), 3);
    static const float F[] = { 55, 55.31f, 82.4f, 110.2f };
    for (int i = 0; i < n; i++) {
        float y = 0;
        for (int k = 0; k < 4; k++) {
            v->z[8 + k] += F[k] / RATE;
            if (v->z[8 + k] >= 1) v->z[8 + k] -= 1;
            y += sine(v->z[8 + k]) * (k == 1 ? 0.4f : k ? 0.45f : 1);
        }
        y *= 0.05f + 0.06f * v->a;
        float w = white(v);
        v->L[i] += y + band(&v->f[0], &c, w) * 0.09f;
        v->R[i] += y + band(&v->f[1], &c, white(v)) * 0.09f;
    }
    EVENTS(0, 9 - 7 * v->b, n) {
        if (v->b < 0.05f) continue;
        float f = 500 * powf(2, (int)(uni(v) * 8) / 5.0f), p = white(v) * 0.8f;
        for (int i = 0, k = 1 + uni(v) * 4; i < k; i++)
            glide(v, MIN(n - 1, at), f * (1 + 0.5f * i), 1, 0.12f + 0.06f * i, 0.035f, p);
    }
    tones(v, n);
}

// ---- noise --------------------------------------------------------------------------------------
static void noise_white(struct voice *v, int n) {  // a: how soft
    float a = pole(18000 * powf(0.09f, v->a));
    for (int i = 0; i < n; i++) {
        v->z[0] += (white(v) - v->z[0]) * a;
        v->z[1] += (white(v) - v->z[1]) * a;
        v->L[i] += v->z[0] * (0.26f + 0.3f * v->a);
        v->R[i] += v->z[1] * (0.26f + 0.3f * v->a);
    }
}

static void noise_pink(struct voice *v, int n) {
    float a = pole(18000 * powf(0.09f, v->a));
    for (int k = 0; k < 2; k++) {
        float *z = v->z + k * 6, *o = k ? v->R : v->L;
        for (int i = 0; i < n; i++) {  // Paul Kellet's filter
            float w = white(v);
            z[0] = 0.99765f * z[0] + w * 0.0990460f;
            z[1] = 0.96300f * z[1] + w * 0.2965164f;
            z[2] = 0.57000f * z[2] + w * 1.0526913f;
            z[3] += (z[0] + z[1] + z[2] + w * 0.1848f - z[3]) * a;
            o[i] += z[3] * (0.115f + 0.05f * v->a);
        }
    }
}

static void noise_brown(struct voice *v, int n) { wash(v, n, v->z, 110 - 60 * v->a, 14, 3.1f + 1.9f * v->a); }

static void vinyl(struct voice *v, int n) {  // a: scratches, b: rumble
    float turn = 0.6f + 0.4f * sine((float)fmod(v->t, 1.8) / 1.8f);
    v->t += n / (double)RATE;
    wash(v, n, v->z, 7000, 1500, 0.018f + 0.012f * v->a);
    wash(v, n, v->z + 4, 70, 20, 0.9f * v->b * turn);
    EVENTS(0, 1 / (4 + 34 * v->a), n)
    ping(v, at, between(v, 1500, 6000), between(v, 0.0002f, 0.0008f), 0.05f + 0.35f * powf(uni(v), 5), white(v) * 0.6f);
    tones(v, n);
}

static void beats(struct voice *v, int n) {  // each ear its own tone; a: 2 to 30 beats a second, b: pitch
    float w = (110 + 230 * v->b) / RATE, w2 = w + (2 + 28 * v->a * v->a) / RATE;
    for (int i = 0; i < n; i++) {
        v->z[0] += w;
        v->z[1] += w2;
        for (int k = 0; k < 2; k++)
            if (v->z[k] >= 1) v->z[k] -= 1;
        v->L[i] += sine(v->z[0]) * 0.2f;
        v->R[i] += sine(v->z[1]) * 0.2f;
    }
}

const char *const nature_groups[] = { "Weather", "Water", "Animals", "Fire and home", "On the way", "Among people",
    "Quiet music", "Noise", NULL };
const struct nkind nature[] = {
    { "rain", "Rain", "g-rain", 0, "A few drops|Cloudburst", "On leaves|On a tin roof", 0.45f, 0.3f, 1.15f, rain },
    { "thunder", "Thunder", "zap", 0, "Now and then|Often", "Far away|Close", 0.45f, 0.45f, 1.05f, thunder },
    { "wind", "Wind", "wind", 0, "Breeze|Storm", "Even|Howling", 0.45f, 0.35f, 1, wind },
    { "leaves", "Wind in the trees", "leaf", 0, "Calm|Windy", "Summer|Autumn", 0.5f, 0.3f, 0.75f, leaves },
    { "chimes", "Wind chimes", "bell", 0, "Calm|Windy", "Metal|Bamboo", 0.5f, 0.1f, 0.45f, chimes },
    { "waves", "Waves", "waves", 1, "Small|Large", "Sand|Pebbles", 0.5f, 0.3f, 0.9f, waves },
    { "stream", "Stream", "droplet", 1, "Brook|River", "Shallow|Deep", 0.5f, 0.35f, 1, stream },
    { "waterfall", "Waterfall", "sort", 1, "Small|Large", "Below|In the spray", 0.5f, 0.35f, 0.75f, waterfall },
    { "under", "Under water", "circle", 1, "Shallow|Deep", "Still|Bubbles", 0.5f, 0.45f, 0.5f, under },
    { "drips", "Drops in a cave", "droplet", 1, "Seldom|Often", "Small|Large", 0.45f, 0.4f, 1.3f, drips },
    { "birds", "Birds", "bird", 2, "One or two|A whole choir", "Garden|Forest", 0.45f, 0.2f, 0.8f, birds },
    { "crickets", "Crickets", "moon-star", 2, "A few|Many", "Cool night|Warm night", 0.5f, 0.45f, 0.75f, crickets },
    { "cicadas", "Cicadas", "sun", 2, "A few|Many", "Even|Swelling", 0.45f, 0.5f, 0.7f, cicadas },
    { "frogs", "Frogs", "g-rain", 2, "One|A pond full", "Large|Small", 0.5f, 0.4f, 0.9f, frogs },
    { "owl", "Owl", "moon", 2, "Seldom|Often", "Alone|Two of them", 0.5f, 0.4f, 1, owl },
    { "gulls", "Seagulls", "bird", 2, "One|A flock", "Quiet|Excited", 0.45f, 0.4f, 1, gulls },
    { "whales", "Whales", "waves", 2, "Seldom|Often", "Alone|A family", 0.6f, 0.4f, 0.8f, whales },
    { "farm", "Farmyard", "home", 2, "Quiet|Lively", "Few hens|Many hens", 0.4f, 0.4f, 0.8f, farm },
    { "cat", "Purring cat", "heart", 2, "Next room|On your lap", "Large|Small", 0.6f, 0.4f, 0.55f, cat },
    { "fire", "Fireplace", "flame", 3, "Embers|Blaze", "Quiet|Crackling", 0.45f, 0.5f, 0.65f, fire },
    { "clock", "Ticking clock", "clock", 3, "Watch|Grandfather clock", NULL, 0.6f, 0, 0.5f, clock_ },
    { "fan", "Fan", "wind", 3, "Slow|Fast", "Air|Humming", 0.4f, 0.4f, 0.95f, fan },
    { "washing", "Washing machine", "circle", 3, "Slow|Fast", "Little water|Much water", 0.4f, 0.6f, 1, washing },
    { "heart", "Heartbeat", "heart", 3, "Asleep|Awake", "Light|Deep", 0.3f, 0.5f, 1, heart },
    { "vinyl", "Record player", "music", 3, "Clean|Scratched", "Silent|Rumbling", 0.5f, 0.4f, 1.9f, vinyl },
    { "train", "Train", "train", 4, "Branch line|Express", "In the compartment|At the window", 0.45f, 0.35f, 0.7f,
        train },
    { "plane", "Aeroplane", "plane", 4, "Quiet engines|Engines", "Front|Back", 0.5f, 0.4f, 0.8f, plane },
    { "ride", "Car at night", "car", 4, "Slow|Fast", "Smooth|Rough road", 0.5f, 0.4f, 0.85f, ride },
    { "boat", "Sailing boat", "feather", 4, "Calm|Swell", "New|Old wood", 0.5f, 0.5f, 1, boat },
    { "steps", "Walking", "walk", 4, "Strolling|Hiking", "Snow|Gravel", 0.35f, 0.3f, 1, steps },
    { "space", "Spaceship", "rocket", 4, "Drifting|Engines", "Silent|Computers", 0.5f, 0.35f, 0.65f, space },
    { "cafe", "Café", "cup", 5, "Three guests|Full house", "Quiet|Cups and spoons", 0.6f, 0.5f, 3.2f, cafe },
    { "city", "City", "car", 5, "Night|Rush hour", "Street|High up", 0.45f, 0.4f, 1.4f, city },
    { "typing", "Typing", "keyboard", 5, "Slow|Fast", "Soft|Clicking", 0.55f, 0.4f, 0.85f, typing },
    { "pads", "Soft chords", "layers", 6, "Dark|Bright", "Still|Moving", 0.35f, 0.5f, 0.8f, pads },
    { "piano", "Slow piano", "music", 6, "Few notes|More notes", "Cheerful|Thoughtful", 0.35f, 0.3f, 0.55f, piano },
    { "bowls", "Singing bowls", "record", 6, "Seldom|Often", "Low|High", 0.45f, 0.4f, 0.7f, bowls },
    { "white", "White noise", "activity", 7, "Sharp|Soft", NULL, 0.35f, 0, 0.45f, noise_white },
    { "pink", "Pink noise", "activity", 7, "Sharp|Soft", NULL, 0.3f, 0, 0.3f, noise_pink },
    { "brown", "Brown noise", "activity", 7, "Deep|Deeper", NULL, 0.3f, 0, 0.42f, noise_brown },
    { "beats", "Two tones", "headphones", 7, "Slow beats|Fast beats", "Low|High", 0.45f, 0.4f, 0.4f, beats },
};
const int nnature = LEN(nature);

// ---- voices and the room ------------------------------------------------------------------------
struct voice *voice_new(int kind) {
    struct voice *v = calloc(1, sizeof(*v));
    static u32 seed;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    v->rnd = ((u32)t.tv_nsec * 2654435761u ^ (++seed * 0x9E3779B9u)) | 1;
    if (getenv("AURA_SEED")) v->rnd = (atoi(getenv("AURA_SEED")) + seed) * 2654435761u | 1;
    for (int i = 0; i < 20; i++) white(v);
    v->kind = kind;
    v->vol = 0.5f;
    if (kind >= 0) v->a = nature[kind].da, v->b = nature[kind].db;
    for (int i = 0; i < LEN(v->s); i++) v->s[i].v = v->s[i].to = uni(v);
    v->on = true;
    return v;
}

enum { SEAM = RATE * 2 };  // how long the end and the beginning of a file overlap

struct voice *voice_file(const char *path) {
    struct track *t = track_open(path);
    if (!t) return NULL;
    struct voice *v = voice_new(-1);
    snprintf(v->path, sizeof(v->path), "%s", path);
    v->file = t;
    v->len = track_secs(t) * RATE;
    v->nhead = MIN(SEAM, v->len / 3);
    v->head = calloc(v->nhead + 1, 2 * sizeof(float));
    v->nhead = track_read(t, v->head, v->nhead);
    track_seek(t, 0);
    return v;
}

void voice_free(struct voice *v) {
    if (!v) return;
    if (v->file) track_close(v->file);
    free(v->head);
    free(v);
}

static void from_file(struct voice *v, int n) {
    float b[NBLOCK * 2];
    for (int got = 0; got < n;) {
        int left = v->len - v->at, k = MIN(n - got, MAX(left, 0)), r = k > 0 ? track_read(v->file, b, k) : 0;
        for (int i = 0; i < r; i++) {
            float x = 1;
            int over = v->nhead - (v->len - v->at - i);  // the last two seconds mix with the first two
            if (v->nhead && over >= 0 && over < v->nhead) {
                x = over / (float)v->nhead;
                float in = sqrtf(x), out = sqrtf(1 - x);
                b[i * 2] = b[i * 2] * out + v->head[over * 2] * in;
                b[i * 2 + 1] = b[i * 2 + 1] * out + v->head[over * 2 + 1] * in;
            }
            v->L[got + i] = b[i * 2] * 0.7f;
            v->R[got + i] = b[i * 2 + 1] * 0.7f;
        }
        got += r;
        v->at += r;
        if (r < k || v->at >= v->len) {  // on, behind the part that was already mixed in
            if (r < k) v->len = MAX(v->at, 1);
            v->at = v->nhead;
            track_seek(v->file, v->nhead / (double)RATE);
            if (v->len <= v->nhead) return;
        }
    }
}

static const int LINES[] = { 1427, 1801, 2137, 2473, 2903, 3331, 3727, 4211 };

struct room {
    float *d[8], lp[8], pre[2][661];
    int at[8], pat;
    float peak;
};

struct room *room_new(void) {
    struct room *r = calloc(1, sizeof(*r));
    for (int i = 0; i < 8; i++) r->d[i] = calloc(LINES[i], sizeof(float));
    r->peak = 1;
    return r;
}

void room_free(struct room *r) {
    for (int i = 0; i < 8; i++) free(r->d[i]);
    free(r);
}

float room_peak(const struct room *r) { return r->peak; }

static void echo(struct room *r, const float *in, float *out) {  // eight delays that feed each other
    for (int i = 0; i < NBLOCK; i++) {
        float y[8], sum = 0, pl = r->pre[0][r->pat], pr = r->pre[1][r->pat];
        r->pre[0][r->pat] = in[i * 2];
        r->pre[1][r->pat] = in[i * 2 + 1];
        r->pat = (r->pat + 1) % 661;
        for (int k = 0; k < 8; k++) {
            y[k] = r->d[k][r->at[k]];
            r->lp[k] += (y[k] - r->lp[k]) * 0.42f;
            sum += r->lp[k];
        }
        sum *= 0.25f;
        for (int k = 0; k < 8; k++) {
            r->d[k][r->at[k]] = (r->lp[k] - sum) * 0.86f + (k & 1 ? pr : pl) * 0.5f + 1e-20f;
            if (++r->at[k] == LINES[k]) r->at[k] = 0;
        }
        out[i * 2] += (y[0] - y[2] + y[4] - y[6]) * 0.4f;
        out[i * 2 + 1] += (y[1] - y[3] + y[5] - y[7]) * 0.4f;
    }
}

static float echo_of(const struct voice *v) {  // how much of it the room gives back
    if (v->kind < 0) return 0.05f;
    const char *id = nature[v->kind].id;
    static const char *const WET[] = { "drips", "whales", "bowls", "piano", "pads", "owl", "thunder", "chimes", "birds",
        "cafe", "gulls", "clock", "farm", "space", "under" };
    static const float HOW[] = { 0.9f, 1, 0.5f, 0.45f, 0.4f, 0.7f, 0.35f, 0.3f, 0.22f, 0.3f, 0.3f, 0.12f, 0.25f, 0.35f,
        0.4f };
    for (int i = 0; i < LEN(WET); i++)
        if (!strcmp(id, WET[i])) return HOW[i];
    return 0.03f;
}

bool nature_mix(struct voice *const *vs, int nv, struct room *room, float volume, float *out) {
    float wet[NBLOCK * 2] = { 0 }, dry[NBLOCK * 2] = { 0 };
    bool any = false;
    for (int j = 0; j < nv; j++) {
        struct voice *v = vs[j];
        float want = v->on ? v->vol * v->vol : 0, far = clampf(v->far, 0, 1);
        if (want < 1e-5f && v->env < 1e-4f) {
            v->env = 0;
            continue;
        }
        any = true;
        memset(v->L, 0, sizeof(v->L));
        memset(v->R, 0, sizeof(v->R));
        if (v->file) from_file(v, NBLOCK);
        else nature[v->kind].run(v, NBLOCK);
        float gain = (v->kind >= 0 ? nature[v->kind].gain : 1) * 4 * (1 - 0.72f * far),
              a = pole(700 + 17000 * (1 - far) * (1 - far)), send = echo_of(v) * (1 + 1.6f * far) + 0.22f * far;
        float p = clampf(v->pan, -1, 1), gl = p > 0 ? 1 - p : 1, gr = p < 0 ? 1 + p : 1,
              cross = 0.5f * fabsf(p);  // what comes from one side is still heard whole
        for (int i = 0; i < NBLOCK; i++) {
            v->env += (want - v->env) * 0.00012f;
            v->gl += (gl - v->gl) * 0.0005f;
            v->gr += (gr - v->gr) * 0.0005f;
            float l = v->L[i], r = v->R[i], m = (l + r) * 0.5f;
            l += (m - l) * cross;
            r += (m - r) * cross;
            v->lp[0] += (l - v->lp[0]) * a;
            v->lp[1] += (r - v->lp[1]) * a;
            float g = v->env * gain;
            l = v->lp[0] * g * (0.25f + 0.75f * v->gl);
            r = v->lp[1] * g * (0.25f + 0.75f * v->gr);
            dry[i * 2] += l;
            dry[i * 2 + 1] += r;
            wet[i * 2] += l * send;
            wet[i * 2 + 1] += r * send;
        }
    }
    echo(room, wet, dry);
    for (int i = 0; i < NBLOCK * 2; i++) {
        float x = dry[i] * volume, y = fabsf(x) * room->peak;  // turned down before it could clip, and slowly up again
        if (y > 0.92f) room->peak *= 0.92f / y;
        else room->peak = MIN(1, room->peak + 2e-6f);
        out[i] = clampf(x * room->peak, -0.98f, 0.98f);
    }
    return any;
}
