// SPDX-License-Identifier: GPL-3.0-or-later
// Colours and effects of Vectra Image Studio. Everything that only looks at one pixel goes into a cube of 33 x 33 x 33
// colours, which takes the same short time for any number of changes.
#include "studio.h"

#include <math.h>

#define N 33
struct cube {
    u64 v[N * N * N];  // three times 21 bits: red, green, blue with 12 bits each
};

u32 st_hash(u32 x, u32 y) {
    u32 h = x * 374761393u + y * 668265263u;
    h = (h ^ h >> 13) * 1274126177u;
    return h ^ h >> 16;
}

// ---- looks ----------------------------------------------------------------------------------------
const char *const ST_PRESET[] = { "Original", "Vivid", "Golden hour", "Teal and orange", "Portrait", "Landscape",
    "Film", "Old film", "Matte", "Fresh", "Arctic", "Forest", "Rose", "Pastel", "Night city", "Dramatic", "Bleached",
    "Cross process", "Honey", "Dusk", "Black and white", "Noir", "Silver", "Sepia", "Blueprint" };
const int ST_PRESETS = LEN(ST_PRESET);

void st_preset(int i, struct slook *l) {
    static const struct slook P[LEN(ST_PRESET)] = {
        [1] = { .contrast = .18f, .vibrance = .45f, .satur = .12f, .clarity = .15f },
        [2] = { .warm = .55f, .expo = .06f, .tone = { .08f, .12f, .11f, .3f }, .vibrance = .2f, .shadow = .15f },
        [3] = { .contrast = .15f, .tone = { .51f, .38f, .08f, .3f }, .vibrance = .15f, .black = .1f },
        [4] = { .expo = .05f,
            .warm = .12f,
            .shadow = .2f,
            .contrast = -.06f,
            .mix = { [1] = { 0, -.12f, .14f } },
            .clarity = -.18f },
        [5] = { .contrast = .12f,
            .clarity = .3f,
            .haze = .15f,
            .mix = { [3] = { -.1f, .25f, 0 }, [5] = { 0, .3f, -.08f } },
            .vibrance = .2f },
        [6] = { .contrast = .08f,
            .fade = .28f,
            .warm = .1f,
            .satur = -.1f,
            .grain = .2f,
            .tone = { .55f, .12f, .12f, .12f } },
        [7] = { .contrast = -.08f,
            .fade = .45f,
            .warm = .35f,
            .satur = -.25f,
            .grain = .35f,
            .vignette = -.35f,
            .tone = { .95f, .14f, .12f, .25f } },
        [8] = { .contrast = -.18f, .fade = .4f, .satur = -.12f, .shadow = .15f },
        [9] = { .expo = .1f, .contrast = .05f, .warm = -.12f, .vibrance = .3f, .shadow = .15f, .white = .1f },
        [10] = { .warm = -.6f, .expo = .06f, .contrast = .1f, .satur = -.15f, .tone = { .6f, .25f, .55f, .12f } },
        [11] = { .mix = { [2] = { .25f, 0, -.05f }, [3] = { .1f, .2f, -.15f } },
            .tone = { .4f, .2f, .15f, .1f },
            .contrast = .1f,
            .warm = -.05f,
            .black = -.1f },
        [12] = { .tone = { .93f, .22f, .97f, .2f }, .fade = .12f, .tint = .2f, .contrast = -.04f },
        [13] = { .contrast = -.22f, .expo = .12f, .fade = .2f, .satur = -.18f, .vibrance = .2f },
        [14] = { .contrast = .22f, .warm = -.25f, .tone = { .66f, .35f, .87f, .22f }, .vibrance = .3f, .black = -.12f },
        [15] = { .contrast = .4f, .clarity = .5f, .satur = -.18f, .vignette = -.3f, .shadow = -.1f },
        [16] = { .satur = -.5f, .contrast = .4f, .white = .15f },
        [17] = { .curve = { [1] = { 4, { 0, .25f, .75f, 1 }, { 0, .16f, .86f, 1 } },
                     [2] = { 3, { 0, .5f, 1 }, { 0, .55f, 1 } },
                     [3] = { 2, { 0, 1 }, { .14f, .84f } } },
            .satur = .12f },
        [18] = { .warm = .4f, .tone = { .1f, .18f, .13f, .35f }, .contrast = -.05f, .fade = .1f },
        [19] = { .expo = -.12f, .tone = { .72f, .35f, .06f, .25f }, .contrast = .06f, .vibrance = .15f },
        [20] = { .satur = -1, .contrast = .08f },
        [21] = { .satur = -1, .contrast = .5f, .black = -.2f, .vignette = -.4f, .clarity = .2f, .grain = .15f },
        [22] = { .satur = -1, .fade = .18f, .contrast = .12f, .tone = { .6f, .08f, .6f, .05f } },
        [23] = { .satur = -1, .tone = { .08f, .5f, .11f, .42f }, .fade = .08f },
        [24] = { .satur = -1, .contrast = .25f, .tone = { .62f, .95f, .58f, .35f } },
    };
    *l = P[CLAMP(i, 0, ST_PRESETS - 1)];
}

void hue_rgb(float h, float s, float l, float *r, float *g, float *b) {
    float c = (1 - fabsf(2 * l - 1)) * s, k = (h - floorf(h)) * 6, x = c * (1 - fabsf(fmodf(k, 2) - 1)), m = l - c / 2,
          q[6][3] = { { c, x, 0 }, { x, c, 0 }, { 0, c, x }, { 0, x, c }, { x, 0, c }, { c, 0, x } };
    int i = CLAMP((int)k, 0, 5);
    *r = q[i][0] + m, *g = q[i][1] + m, *b = q[i][2] + m;
}

static float soft(float x) {
    x = clampf(x, 0, 1);
    return x * x * (3 - 2 * x);
}

static void curve_table(const struct scurve *c, float *t) {  // 256 values; never turns back between two points
    float d[CPTS], m[CPTS];
    int n = MIN(c->n, CPTS);
    if (n < 2) {
        for (int i = 0; i < 256; i++) t[i] = i / 255.f;
        return;
    }
    for (int i = 0; i < n - 1; i++) d[i] = (c->y[i + 1] - c->y[i]) / MAX(c->x[i + 1] - c->x[i], 1e-4f);
    m[0] = d[0], m[n - 1] = d[n - 2];
    for (int i = 1; i < n - 1; i++) m[i] = d[i - 1] * d[i] <= 0 ? 0 : 2 * d[i - 1] * d[i] / (d[i - 1] + d[i]);
    for (int i = 0, k = 0; i < 256; i++) {
        float x = i / 255.f;
        while (k < n - 2 && x > c->x[k + 1]) k++;
        float h = MAX(c->x[k + 1] - c->x[k], 1e-4f), u = clampf((x - c->x[k]) / h, 0, 1), u2 = u * u, u3 = u2 * u;
        t[i] = clampf((2 * u3 - 3 * u2 + 1) * c->y[k] + (u3 - 2 * u2 + u) * h * m[k] +
                (-2 * u3 + 3 * u2) * c->y[k + 1] + (u3 - u2) * h * m[k + 1],
            0, 1);
    }
}

struct tables {
    float c[4][256];
    bool curved, mixed;
};

static float from(const float *t, float x) {
    x = clampf(x, 0, 1) * 255;
    int i = x;
    return i > 254 ? t[255] : t[i] + (t[i + 1] - t[i]) * (x - i);
}

static void grade_one(const struct slook *l, const struct tables *t, float *v) {
    float L;
#define LUMA (v[0] * .299f + v[1] * .587f + v[2] * .114f)
    if (l->expo) {
        float k = exp2f(l->expo * 2);
        for (int i = 0; i < 3; i++) {
            float q = powf(v[i], 2.2f) * k;
            if (k > 1 && q > .7f) q = .7f + .3f * (1 - expf(-(q - .7f) / .3f));
            v[i] = powf(q, 1 / 2.2f);
        }
    }
    if (l->white || l->black)
        for (int i = 0; i < 3; i++) {
            float a = v[i], b = 1 - a;
            v[i] = a + l->black * .22f * b * b * b + l->white * .22f * a * a * a;
        }
    if (l->high || l->shadow) {
        L = clampf(LUMA, 0, 1);
        float ws = (1 - L) * (1 - L) * L * 4, wh = L * L * (1 - L) * 4;
        if (L > .75f) wh = MAX(wh, .56f * soft((L - .5f) * 2) * (l->high < 0 ? 1 : .6f));
        float to = clampf(L + l->shadow * .38f * ws + l->high * .38f * wh, 0, 1), k = L > .004f ? to / L : 1;
        for (int i = 0; i < 3; i++) v[i] = v[i] * k;
    }
    if (l->contrast)
        for (int i = 0; i < 3; i++) {
            float a = clampf(v[i], 0, 1);
            v[i] =
                l->contrast > 0 ? a + (soft(a) - a) * l->contrast * 1.7f : .5f + (a - .5f) * (1 + l->contrast * .75f);
        }
    if (t->curved)
        for (int i = 0; i < 3; i++) v[i] = from(t->c[i + 1], from(t->c[0], v[i]));
    if (l->warm || l->tint) {
        L = LUMA;
        v[0] *= 1 + .2f * l->warm + .06f * l->tint, v[1] *= 1 + .02f * l->warm - .13f * l->tint,
            v[2] *= 1 - .24f * l->warm + .06f * l->tint;
        float n = LUMA, k = n > .004f ? 1 + (L / n - 1) * .7f : 1;
        for (int i = 0; i < 3; i++) v[i] *= k;
    }
    for (int i = 0; i < 3; i++) v[i] = clampf(v[i], 0, 1);
    if (t->mixed || l->vibrance || l->satur) {
        float hi = MAX(v[0], MAX(v[1], v[2])), lo = MIN(v[0], MIN(v[1], v[2])), d = hi - lo, li = (hi + lo) / 2, h = 0,
              s = d < 1e-4f ? 0 : d / (1 - fabsf(2 * li - 1) + 1e-4f);
        if (d > 1e-4f)
            h = hi == v[0]   ? (v[1] - v[2]) / d + (v[1] < v[2] ? 6 : 0)
                : hi == v[1] ? (v[2] - v[0]) / d + 2
                             : (v[0] - v[1]) / d + 4;
        h /= 6;
        if (t->mixed && d > 1e-4f) {
            static const float AT[HUES + 1] = { 0, .083f, .167f, .333f, .5f, .639f, .764f, .889f, 1 };
            int k = 0;
            while (k < HUES - 1 && h > AT[k + 1]) k++;
            float f = soft((h - AT[k]) / (AT[k + 1] - AT[k])), q[3];
            for (int i = 0; i < 3; i++) q[i] = l->mix[k][i] * (1 - f) + l->mix[(k + 1) % HUES][i] * f;
            float w = MIN(1, s * 2.5f);
            h += q[0] * .083f;
            s *= 1 + q[1] * w;
            li = clampf(li + q[2] * .22f * w, 0, 1);
        }
        s = clampf(s, 0, 1);
        if (l->vibrance)
            s = clampf(s *
                    (1 +
                        l->vibrance *
                            (l->vibrance > 0 ? 1.1f * (1 - s) * (1 - .35f * (h > .02f && h < .11f))
                                             : .8f * (1 - s * .4f))),
                0, 1);
        L = LUMA;
        if (l->satur <= -1) s = 0;
        hue_rgb(h, s, li, v, v + 1, v + 2);
        if (l->satur || s == 0) {
            float g = l->satur <= -1 ? L : LUMA, k = 1 + l->satur * (l->satur > 0 ? 1.1f : 1);
            for (int i = 0; i < 3; i++) v[i] = clampf(g + (v[i] - g) * k, 0, 1);
        }
    }
    for (int e = 0; e < 2; e++)
        if (l->tone[e * 2 + 1] > 0) {
            float c[3], w = e ? soft((LUMA - .35f) / .6f) : 1 - soft(LUMA / .6f);
            hue_rgb(l->tone[e * 2], 1, .5f, c, c + 1, c + 2);
            L = LUMA;
            float b = c[0] * .299f + c[1] * .587f + c[2] * .114f;
            w *= l->tone[e * 2 + 1] * .5f;
            for (int i = 0; i < 3; i++) v[i] = clampf(v[i] + (c[i] - b) * w * (e ? .75f : .6f), 0, 1);
        }
    if (l->fade > 0)
        for (int i = 0; i < 3; i++) v[i] = v[i] * (1 - .3f * l->fade) + .15f * l->fade;
    if (l->fx == FXS_DUO || l->fx == FXS_INVERT) {
        float a = l->fx_a, g = clampf((LUMA - .5f) * (1 + l->fx_b) + .5f, 0, 1);
        for (int i = 0; i < 3; i++) {
            float c0 = (l->fx_c[0] >> (16 - i * 8) & 255) / 255.f, c1 = (l->fx_c[1] >> (16 - i * 8) & 255) / 255.f,
                  to = l->fx == FXS_INVERT ? 1 - v[i] : c0 + (c1 - c0) * g;
            v[i] += (to - v[i]) * a;
        }
    }
#undef LUMA
}

static bool plain_look(const struct slook *l) {
    static const struct slook none;
    struct slook a = *l;
    a.clarity = a.haze = a.sharp = a.noise = a.vignette = a.grain = a.glow = a.blur_a = a.bx = a.by = a.bw = a.bturn =
        0;
    a.blur = 0, a.key = false, a.key_c = 0, a.key_a = a.key_soft = 0;
    if (a.fx != FXS_DUO && a.fx != FXS_INVERT) a.fx = 0, a.fx_a = a.fx_b = 0, a.fx_c[0] = a.fx_c[1] = 0;
    if (!a.preset || a.amount <= 0) a.preset = 0, a.amount = 0;
    for (int i = 0; i < 4; i++)
        if (a.curve[i].n < 2) a.curve[i] = none.curve[i];
    return st_same_look(&a, &none);
}

static void tables_of(const struct slook *l, struct tables *t) {
    t->curved = t->mixed = false;
    for (int i = 0; i < 4; i++) curve_table(&l->curve[i], t->c[i]), t->curved |= l->curve[i].n > 1;
    for (int i = 0; i < HUES; i++) t->mixed |= l->mix[i][0] || l->mix[i][1] || l->mix[i][2];
}

struct cube *cube_make(const struct slook *l) {
    if (plain_look(l)) return NULL;
    struct cube *c = malloc(sizeof(*c));
    struct tables *t = malloc(sizeof(*t) * 2);
    struct slook pre;
    bool two = l->preset && l->amount > 0;
    tables_of(l, t);
    if (two) st_preset(l->preset, &pre), tables_of(&pre, t + 1);
    for (int r = 0, i = 0; r < N; r++)
        for (int g = 0; g < N; g++)
            for (int b = 0; b < N; b++, i++) {
                float v[3] = { r / (N - 1.f), g / (N - 1.f), b / (N - 1.f) };
                if (two) {
                    float q[3] = { v[0], v[1], v[2] };
                    grade_one(&pre, t + 1, q);
                    for (int k = 0; k < 3; k++) v[k] = clampf(v[k] + (q[k] - v[k]) * l->amount, 0, 1);
                }
                grade_one(l, t, v);
                u64 o = 0;
                for (int k = 0; k < 3; k++) o = o << 21 | (u64)(clampf(v[k], 0, 1) * 4080 + .5f);
                c->v[i] = o;
            }
    free(t);
    return c;
}

void cube_run(const struct cube *c, struct image *m) {
    static u16 at[256], part[256];
    if (!at[255])
        for (int i = 0; i < 256; i++) {
            int p = i * (N - 1) * 256 / 255;
            at[i] = MIN(p >> 8, N - 2), part[i] = p - (at[i] << 8);
        }
    size_t n = (size_t)m->w * m->h;
    u32 last = 0, got = 0;
    for (size_t i = 0; i < n; i++) {
        u32 p = m->px[i], a = p >> 24;
        if (!a) continue;
        if (p == last) {
            m->px[i] = got;
            continue;
        }
        last = p;
        int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
        if (a < 255) r = MIN(r * 255u / a, 255u), g = MIN(g * 255u / a, 255u), b = MIN(b * 255u / a, 255u);
        const u64 *q = &c->v[(at[r] * N + at[g]) * N + at[b]];
        u32 fr = part[r], fg = part[g], fb = part[b];
        const int R_ = N * N, G_ = N;
        u64 s;
        if (fr >= fg)
            s = fg >= fb   ? q[0] * (256 - fr) + q[R_] * (fr - fg) + q[R_ + G_] * (fg - fb) + q[R_ + G_ + 1] * fb
                : fr >= fb ? q[0] * (256 - fr) + q[R_] * (fr - fb) + q[R_ + 1] * (fb - fg) + q[R_ + G_ + 1] * fg
                           : q[0] * (256 - fb) + q[1] * (fb - fr) + q[R_ + 1] * (fr - fg) + q[R_ + G_ + 1] * fg;
        else
            s = fr >= fb   ? q[0] * (256 - fg) + q[G_] * (fg - fr) + q[R_ + G_] * (fr - fb) + q[R_ + G_ + 1] * fb
                : fg >= fb ? q[0] * (256 - fg) + q[G_] * (fg - fb) + q[G_ + 1] * (fb - fr) + q[R_ + G_ + 1] * fr
                           : q[0] * (256 - fb) + q[1] * (fb - fg) + q[G_ + 1] * (fg - fr) + q[R_ + G_ + 1] * fr;
        // 4080 * 256 for the brightest one
        r = ((s >> 42 & 0x1FFFFF) + 2048) >> 12, g = ((s >> 21 & 0x1FFFFF) + 2048) >> 12,
        b = ((s & 0x1FFFFF) + 2048) >> 12;
        got = a << 24 | (u32)MIN(r, 255) << 16 | (u32)MIN(g, 255) << 8 | MIN(b, 255);
        m->px[i] = got = premul(got);
    }
}

// ---- blurring -------------------------------------------------------------------------------------
static void line8(const u8 *s, u8 *o, int n, int step, int r) {  // the mean of 2 r + 1
    int sum = s[0] * (r + 1), d = 2 * r + 1, k = (1 << 20) / d;
    for (int i = 1; i <= r; i++) sum += s[MIN(i, n - 1) * step];
    for (int i = 0; i < n; i++) {
        o[i * step] = (sum * (i64)k + (1 << 19)) >> 20;
        sum += s[MIN(i + r + 1, n - 1) * step] - s[MAX(i - r, 0) * step];
    }
}

static void blur8(u8 *p, int w, int h, int r) {
    if (r < 1) return;
    u8 *t = malloc((size_t)w * h);
    if (!t) return;
    for (int k = 0; k < 2; k++) {
        for (int y = 0; y < h; y++) line8(p + (size_t)y * w, t + (size_t)y * w, w, 1, r);
        for (int x = 0; x < w; x++) line8(t + x, p + x, h, w, r);
    }
    free(t);
}

static int light_of(u32 p) { return ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 151 + (p & 255) * 28) >> 8; }

static u8 *grey_of(const struct image *m) {
    size_t n = (size_t)m->w * m->h;
    u8 *g = malloc(n + 1);
    for (size_t i = 0; g && i < n; i++) g[i] = light_of(m->px[i]);
    return g;
}

static inline u32 shift(u32 p, int d) {  // the same step for all three
    int a = p >> 24, r = (int)(p >> 16 & 255) + d, g = (int)(p >> 8 & 255) + d, b = (int)(p & 255) + d;
    return (u32)a << 24 | (u32)CLAMP(r, 0, a) << 16 | (u32)CLAMP(g, 0, a) << 8 | (u32)CLAMP(b, 0, a);
}

static inline u32 mixed(u32 a, u32 b, u32 t) {  // t 0..256
    u32 rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF,
        ag = ((a >> 8 & 0xFF00FF) * (256 - t) + (b >> 8 & 0xFF00FF) * t) & 0xFF00FF00;
    return rb | ag;
}

static int size_px(const struct where *a, float part) { return lroundf(part * MAX(a->W, a->H)); }

static int blur_r(const struct slook *l, const struct where *a) {
    return MAX(1, size_px(a, (l->blur == SB_MOTION ? .05f : .022f) * l->blur_a * l->blur_a + .0004f));
}
static int fx_size(const struct slook *l, const struct where *a) {
    switch (l->fx) {
    case FXS_PIXEL: return MAX(2, size_px(a, .003f + .05f * l->fx_b * l->fx_b));
    case FXS_DOTS: return MAX(3, size_px(a, .004f + .02f * l->fx_b));
    case FXS_OIL: return MAX(1, size_px(a, .0012f + .006f * l->fx_b));
    case FXS_SKETCH: return MAX(1, size_px(a, .002f + .008f * l->fx_b));
    case FXS_GLITCH: return MAX(1, size_px(a, .002f + .02f * l->fx_a));
    case FXS_INK:
    case FXS_COMIC:
    case FXS_EMBOSS: return MAX(1, size_px(a, .0006f + .0016f * l->fx_b));
    }
    return 0;
}

int fx_margin(const struct slook *l, const struct where *a) {
    int m = 0;
    struct slook p = { 0 };
    if (l->preset && l->amount > 0) st_preset(l->preset, &p);
    if (l->clarity || p.clarity) m += 2 * MAX(2, size_px(a, .012f)) + 2;
    if (l->haze || p.haze) m += 2 * MAX(3, size_px(a, .025f)) + 2;
    if (l->sharp > 0) m += 4;
    if (l->noise > 0) m += 7;
    if (l->fx && l->fx_a > 0) m += fx_size(l, a) * (l->fx == FXS_OIL || l->fx == FXS_SKETCH ? 3 : 2) + 3;
    if (l->blur && l->blur_a > 0) m += blur_r(l, a) * 2 + 4;
    if (l->glow > 0) m += 2 * MAX(2, size_px(a, .012f)) + 4;
    return m;
}

// ---- effects --------------------------------------------------------------------------------------
static void quiet(struct image *m,
    float k) {  // noise goes, edges stay: means along the rows, then down the columns, of what is alike
    int t = 6 + k * 40, w = m->w, h = m->h;
    u16 near[256];
    for (int i = 0; i < 256; i++) near[i] = i >= t * 2 ? 0 : 256 * (1 - soft(i / (t * 2.f)));
    u32 *o = malloc(MAX(w, h) * sizeof(*o));
    for (int pass = 0; o && pass < 2; pass++) {
        int lines = pass ? w : h, n = pass ? h : w;
        size_t step = pass ? w : 1;
        for (int i = 0; i < lines; i++) {
            u32 *p = m->px + (pass ? (size_t)i : (size_t)i * w);
            for (int x = 0; x < n; x++) {
                u32 c = p[x * step], sw = 0, s[3] = { 0 };
                int l0 = light_of(c);
                for (int d = -3; d <= 3; d++) {
                    u32 q = p[CLAMP(x + d, 0, n - 1) * step], f = near[abs(light_of(q) - l0)];
                    sw += f, s[0] += (q & 255) * f, s[1] += (q >> 8 & 255) * f, s[2] += (q >> 16 & 255) * f;
                }
                o[x] = (c & 0xFF000000) | s[2] / sw << 16 | s[1] / sw << 8 | s[0] / sw;
            }
            for (int x = 0; x < n; x++) p[x * step] = o[x];
        }
    }
    free(o);
}

static void local(struct image *m, float k, int r, bool haze) {  // more or less contrast with what is around
    u8 *g = grey_of(m);
    if (!g) return;
    blur8(g, m->w, m->h, r);
    int a = k * (haze ? 150 : 170);
    size_t n = (size_t)m->w * m->h;
    for (size_t i = 0; i < n; i++) {
        u32 p = m->px[i];
        if (!(p >> 24)) continue;
        int L = light_of(p), d = (L - g[i]) * a / 256, mid = 255 - abs(2 * L - 255) * (haze ? 0 : 1) / 2;
        d = d * mid / 255;
        if (haze) {  // the milk in dark places goes too
            int lift = g[i] * a / (a > 0 ? 1100 : 900);
            d -= (255 - L) * lift / 255;
        }
        m->px[i] = shift(p, d);
    }
    free(g);
}

static void crisp(struct image *m, float k) {
    int w = m->w, h = m->h, a = k * 420;
    if (w < 3 || h < 3) return;
    u8 *g = grey_of(m), *b = g ? malloc((size_t)w * h) : NULL;
    if (b) {
        memcpy(b, g, (size_t)w * h);
        blur8(b, w, h, 1);
        for (size_t i = 0; i < (size_t)w * h; i++) {
            int d = (g[i] - b[i]) * a / 256;
            if (d > -2 && d < 2) continue;  // noise is not made stronger
            m->px[i] = shift(m->px[i], CLAMP(d, -70, 70));
        }
    }
    free(g), free(b);
}

static void poster(struct image *m, float k, float a) {
    int n = 2 + lroundf((1 - k) * 9);
    u8 t[256];
    for (int i = 0; i < 256; i++) t[i] = MIN(i * n / 256, n - 1) * 255 / (n - 1);
    for (size_t i = 0; i < (size_t)m->w * m->h; i++) {
        u32 p = m->px[i],
            q = premul(p >> 24 << 24 | (u32)t[p >> 16 & 255] << 16 | (u32)t[p >> 8 & 255] << 8 | t[p & 255]);
        m->px[i] = mixed(p, q, a * 256);
    }
}

static void edges(const struct image *m, u8 *o, int d) {  // how strongly it changes from here to there
    int w = m->w, h = m->h;
    u8 *g = grey_of(m);
    if (d > 1) blur8(g, w, h, d / 2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int x0 = MAX(x - d, 0), x1 = MIN(x + d, w - 1);
            const u8 *a = g + (size_t)MAX(y - d, 0) * w, *b = g + (size_t)y * w, *c = g + (size_t)MIN(y + d, h - 1) * w;
            int gx = a[x1] + 2 * b[x1] + c[x1] - a[x0] - 2 * b[x0] - c[x0],
                gy = c[x0] + 2 * c[x] + c[x1] - a[x0] - 2 * a[x] - a[x1];
            o[(size_t)y * w + x] = MIN(255, (abs(gx) + abs(gy)) / 3);
        }
    free(g);
}

static void oil(struct image *m, int r, float a) {  // the calmest of four neighbourhoods
    int w = m->w, h = m->h;
    size_t n = (size_t)w * h;
    struct image *b = pix_copy(m);
    u8 *g = grey_of(m), *var = malloc(n);
    if (!b || !g || !var) goto out;
    u8 *mean = malloc(n);
    if (!mean) goto out;
    memcpy(mean, g, n);
    blur8(mean, w, h, r);
    for (size_t i = 0; i < n; i++) var[i] = MIN(255, abs(g[i] - mean[i]) * 2);
    free(mean);
    blur8(var, w, h, r);
    image_blur(b, r * 2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t at = 0;
            int least = 999;
            for (int k = 0; k < 5; k++) {
                static const i8 D[5][2] = { { 0, 0 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
                size_t i = (size_t)CLAMP(y + D[k][1] * r, 0, h - 1) * w + CLAMP(x + D[k][0] * r, 0, w - 1);
                if (var[i] < least) least = var[i], at = i;
            }
            size_t i = (size_t)y * w + x;
            u32 p = m->px[i], q = b->px[at];
            m->px[i] = (p & 0xFF000000) | (mixed(p, q, a * 256) & 0xFFFFFF);
        }
    crisp(m, .35f * a);
out:
    image_free(b), free(g), free(var);
}

static void pixels(struct image *m, const struct where *a, int s, float k, bool dots, u32 ink) {
    int w = m->w, h = m->h, fx = a->x / s, fy = a->y / s;
    for (int cy = fy; cy * s < a->y + h; cy++)
        for (int cx = fx; cx * s < a->x + w; cx++) {
            int x0 = MAX(cx * s - a->x, 0), y0 = MAX(cy * s - a->y, 0), x1 = MIN((cx + 1) * s - a->x, w),
                y1 = MIN((cy + 1) * s - a->y, h);
            if (x1 <= x0 || y1 <= y0) continue;
            u32 t[4] = { 0 }, n = 0;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++, n++) {
                    u32 p = m->px[(size_t)y * w + x];
                    for (int c = 0; c < 4; c++) t[c] += p >> (c * 8) & 255;
                }
            u32 v = 0;
            for (int c = 0; c < 4; c++) v |= t[c] / n << (c * 8);
            float r = 0, mx = (cx + .5f) * s - a->x, my = (cy + .5f) * s - a->y;
            if (dots) r = s * .72f * sqrtf(1 - light_of(v) / 255.f);
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    u32 *p = &m->px[(size_t)y * w + x], q = v;
                    if (dots) {
                        float d = clampf(r - hypotf(x + .5f - mx, y + .5f - my) + .5f, 0, 1);
                        q = mixed(0xFFFFFFFF, ink ? 0xFF000000 | ink : v, d * 256);
                        q = scale8(q, *p >> 24);
                    }
                    *p = mixed(*p, q, k * 256);
                }
        }
}

static void artistic(const struct slook *l, struct image *m, const struct where *a) {
    int w = m->w, h = m->h, s = fx_size(l, a), t = clampf(l->fx_a, 0, 1) * 256;
    size_t n = (size_t)w * h;
    switch (l->fx) {
    case FXS_PIXEL: pixels(m, a, s, l->fx_a, false, 0); break;
    case FXS_DOTS: pixels(m, a, s, l->fx_a, true, l->fx_c[0]); break;
    case FXS_POSTER: poster(m, l->fx_b, l->fx_a); break;
    case FXS_OIL: oil(m, s, l->fx_a); break;
    case FXS_LIMIT: {  // black and white, nothing between
        int at = 40 + l->fx_b * 175;
        for (size_t i = 0; i < n; i++) {
            u32 p = m->px[i], v = CLAMP((light_of(p) - at) * 24 + 128, 0, 255);
            m->px[i] = mixed(p, premul((p & 0xFF000000) | v * 0x10101), t);
        }
        break;
    }
    case FXS_SKETCH: {
        u8 *g = grey_of(m), *b = malloc(n);
        if (b) {
            for (size_t i = 0; i < n; i++) b[i] = 255 - g[i];
            blur8(b, w, h, s);
            for (size_t i = 0; i < n; i++) {
                int v = MIN(255, g[i] * 256 / (256 - b[i]));
                v = v * v / 255;
                m->px[i] = mixed(m->px[i], premul((m->px[i] & 0xFF000000) | (u32)v * 0x10101), t);
            }
        }
        free(g), free(b);
        break;
    }
    case FXS_INK:
    case FXS_COMIC: {
        u8 *e = malloc(n);
        if (!e) break;
        edges(m, e, s);
        if (l->fx == FXS_COMIC) poster(m, .55f, l->fx_a);
        for (size_t i = 0; i < n; i++) {
            u32 p = m->px[i];
            int k = CLAMP((e[i] - 24) * 3, 0, 255);
            u32 q = l->fx == FXS_COMIC ? scale8(p | 0, 255) : premul((p & 0xFF000000) | (u32)(255 - k) * 0x10101);
            if (l->fx == FXS_COMIC) {
                u32 d = scale8(p, 255 - k * t / 256);
                q = (p & 0xFF000000) | (d & 0xFFFFFF);
                m->px[i] = q;
            } else m->px[i] = mixed(p, q, t);
        }
        free(e);
        break;
    }
    case FXS_EMBOSS: {
        u8 *g = grey_of(m);
        for (int y = 0; g && y < h; y++)
            for (int x = 0; x < w; x++) {
                int d =
                    g[(size_t)MAX(y - s, 0) * w + MAX(x - s, 0)] - g[(size_t)MIN(y + s, h - 1) * w + MIN(x + s, w - 1)];
                u32 *p = &m->px[(size_t)y * w + x], v = CLAMP(128 - d, 0, 255);
                *p = mixed(*p, premul((*p & 0xFF000000) | v * 0x10101), t);
            }
        free(g);
        break;
    }
    case FXS_GLITCH: {
        u32 *row = malloc(w * 4);
        int band = MAX(2, size_px(a, .012f));
        for (int y = 0; row && y < h; y++) {
            u32 *p = m->px + (size_t)y * w, r = st_hash((a->y + y) / band, 77);
            int d = r % 100 < 14 ? (int)(r >> 8) % (s * 3 + 1) - s : 0;
            memcpy(row, p, w * 4);
            for (int x = 0; x < w; x++) {
                u32 q0 = row[CLAMP(x + d - s, 0, w - 1)], q1 = row[CLAMP(x + d, 0, w - 1)],
                    q2 = row[CLAMP(x + d + s, 0, w - 1)];
                p[x] = (p[x] & 0xFF000000) | (q0 & 0xFF0000) | (q1 & 0xFF00) | (q2 & 0xFF);
                if ((a->y + y) / MAX(1, band / 4) % 2) p[x] = shift(p[x], -(int)(l->fx_b * 40));
            }
        }
        free(row);
        break;
    }
    }
}

static void motion(struct image *m, int r, float deg) {
    struct image *s = pix_copy(m);
    if (!s) return;
    float dx = cosf(deg / 57.29578f), dy = sinf(deg / 57.29578f);
    int n = MIN(24, 2 * r + 1);
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            u32 t[4] = { 0 };
            for (int i = 0; i < n; i++) {
                float f = (i / (n - 1.f) * 2 - 1) * r;
                u32 p = s->px[(size_t)CLAMP((int)(y + dy * f + .5f), 0, m->h - 1) * m->w +
                    CLAMP((int)(x + dx * f + .5f), 0, m->w - 1)];
                for (int c = 0; c < 4; c++) t[c] += p >> (c * 8) & 255;
            }
            m->px[(size_t)y * m->w + x] = t[3] / n << 24 | t[2] / n << 16 | t[1] / n << 8 | t[0] / n;
        }
    image_free(s);
}

static void blurred(const struct slook *l, struct image *m, const struct where *a) {
    int r = blur_r(l, a);
    if (l->blur == SB_MOTION) return motion(m, r, l->bturn);
    if (l->blur == SB_WHOLE) return image_blur(m, r);
    struct image *b = pix_copy(m);
    if (!b) return;
    image_blur(b, r);
    float cx = l->bx * a->W, cy = l->by * a->H, big = MAX(a->W, a->H), in = MAX(.02f, l->bw) * big * .5f,
          out = in + big * .16f, s = sinf(l->bturn / 57.29578f), c = cosf(l->bturn / 57.29578f);
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            float dx = a->x + x - cx, dy = a->y + y - cy,
                  d = l->blur == SB_ROUND ? hypotf(dx, dy) : fabsf(dy * c - dx * s);
            int t = 256 * soft((d - in) / (out - in));
            size_t i = (size_t)y * m->w + x;
            if (t) m->px[i] = mixed(m->px[i], b->px[i], t);
        }
    image_free(b);
}

static void glowing(struct image *m, float k, int r) {
    struct image *b = pix_copy(m);
    if (!b) return;
    for (size_t i = 0; i < (size_t)b->w * b->h; i++) {
        int L = light_of(b->px[i]), t = CLAMP((L - 90) * 2, 0, 255);
        b->px[i] = scale8(b->px[i], t);
    }
    image_blur(b, r);
    int a = k * 200;
    for (size_t i = 0; i < (size_t)m->w * m->h; i++) {
        u32 p = m->px[i], q = b->px[i], o = p & 0xFF000000, al = p >> 24;
        for (int s = 0; s < 24; s += 8) {
            u32 u = p >> s & 255, v = (q >> s & 255) * a / 256;
            o |= MIN(u + v - u * v / 255, al) << s;
        }
        m->px[i] = o;
    }
    image_free(b);
}

void fx_early(const struct slook *l, struct image *m, const struct where *a) {
    (void)a;
    if (l->noise > 0) quiet(m, l->noise);
}

void fx_run(const struct slook *l, struct image *m, const struct where *a) {
    struct slook p = { 0 };
    float k = l->preset ? clampf(l->amount, 0, 1) : 0;
    if (k > 0) st_preset(l->preset, &p);
    float haze = l->haze + p.haze * k, clar = l->clarity + p.clarity * k, vig = l->vignette + p.vignette * k,
          grain = clampf(l->grain + p.grain * k, 0, 1);
    if (haze) local(m, clampf(haze, -1, 1), MAX(3, size_px(a, .025f)), true);
    if (clar) local(m, clampf(clar, -1, 1), MAX(2, size_px(a, .012f)), false);
    if (l->sharp > 0) crisp(m, l->sharp);
    if (l->fx && l->fx_a > 0) artistic(l, m, a);
    if (l->blur && l->blur_a > 0) blurred(l, m, a);
    if (l->glow > 0) glowing(m, l->glow, MAX(2, size_px(a, .012f)));
    if (vig) {
        float cx = a->W / 2.f, cy = a->H / 2.f;
        for (int y = 0; y < m->h; y++) {
            float dy = (a->y + y + .5f - cy) / cy;
            for (int x = 0; x < m->w; x++) {
                float dx = (a->x + x + .5f - cx) / cx, d = soft((dx * dx + dy * dy - .25f) / 1.75f) * fabsf(vig);
                u32 *q = &m->px[(size_t)y * m->w + x];
                if (d < .002f) continue;
                *q = vig < 0 ? (*q & 0xFF000000) | (scale8(*q, 255 - d * 235) & 0xFFFFFF)
                             : mixed(*q, scale8(0xFFFFFFFF, *q >> 24), d * 230);
            }
        }
    }
    if (grain > 0) {
        float cell = MAX(1, 1.3f * a->k);
        int g = grain * 90;
        for (int y = 0; y < m->h; y++)
            for (int x = 0; x < m->w; x++) {
                u32 *q = &m->px[(size_t)y * m->w + x], r = st_hash((a->x + x) / cell, (a->y + y) / cell);
                int d = (int)((r & 255) + (r >> 8 & 255)) - 255, L = light_of(*q);
                *q = shift(*q, d * g / 256 * (300 - abs(L * 2 - 255)) / 300);
            }
    }
    if (l->key) {
        int r = l->key_c >> 16 & 255, g = l->key_c >> 8 & 255, b = l->key_c & 255;
        float in = 6 + l->key_a * 200, out = in + 4 + l->key_soft * 90;
        for (size_t i = 0; i < (size_t)m->w * m->h; i++) {
            u32 q = m->px[i];
            if (q >> 24 < 8) continue;
            int dr = (int)(q >> 16 & 255) - r, dg = (int)(q >> 8 & 255) - g, db = (int)(q & 255) - b,
                dy = (dr * 77 + dg * 151 + db * 28) >> 8;
            float d =
                sqrtf((dr - dy) * (dr - dy) + (dg - dy) * (dg - dy) + (db - dy) * (db - dy)) * 1.5f + abs(dy) * .8f;
            if (d < out) m->px[i] = d <= in ? 0 : scale8(q, 255 * (d - in) / (out - in));
        }
    }
}

// ---- a part of the picture ------------------------------------------------------------------------
int area_margin(const struct sobj *o, float k) {
    float big = MAX(o->w, o->h) * k;
    return o->area == SA_BLUR  ? 2 + big * (.02f + .12f * o->amount) * 2
        : o->area == SA_MOSAIC ? MAX(4, big * (.03f + .1f * o->amount))
                               : 0;
}

void area_run(const struct sobj *o, struct image *m, const struct where *a, const float *q) {
    float x = q[0], y = q[1], w = q[2], h = q[3], big = MAX(w, h), k = clampf(o->amount, 0, 1);
    int x0 = MAX(0, floorf(x)), y0 = MAX(0, floorf(y)), x1 = MIN(m->w, ceilf(x + w)), y1 = MIN(m->h, ceilf(y + h));
    if (x1 <= x0 || y1 <= y0) return;
    struct image *b = NULL;
    int bx = 0, by = 0;
    if (o->area == SA_BLUR || o->area == SA_MOSAIC) {
        int e = area_margin(o, 1.f * w / MAX(o->w, .01f));
        bx = MAX(0, x0 - e), by = MAX(0, y0 - e);
        b = pix_crop(m, bx, by, MIN(m->w, x1 + e) - bx, MIN(m->h, y1 + e) - by);
        if (!b) return;
        if (o->area == SA_BLUR) image_blur(b, MAX(2, big * (.02f + .12f * k)));
        else {
            struct where at = { a->x + bx, a->y + by, a->W, a->H, a->k };
            pixels(b, &at, MAX(4, big * (.03f + .1f * k)), 1, false, 0);
        }
    }
    float edge = o->area == SA_BLUR || o->area == SA_MOSAIC || o->area == SA_COVER ? 1 : MIN(w, h) * .3f, rx = w / 2,
          ry = h / 2;
    for (int j = y0; j < y1; j++)
        for (int i = x0; i < x1; i++) {
            float dx = i + .5f - x - rx, dy = j + .5f - y - ry, in;
            if (o->round) {
                float d = hypotf(dx / rx, dy / ry);
                in = clampf((1 - d) * MIN(rx, ry) / edge, 0, 1);
            } else in = clampf(MIN(rx - fabsf(dx), ry - fabsf(dy)) / edge + (edge <= 1 ? .5f : 0), 0, 1);
            if (in <= 0) continue;
            if (edge > 1) in = soft(in);
            u32 *p = &m->px[(size_t)j * m->w + i], v = *p;
            int al = v >> 24, r = v >> 16 & 255, g = v >> 8 & 255, c = v & 255, L = light_of(v);
            switch (o->area) {
            case SA_BLUR:
            case SA_MOSAIC: v = b->px[(size_t)(j - by) * b->w + (i - bx)]; break;
            case SA_COVER: v = 0xFF000000 | o->col; break;
            case SA_LIGHT:
            case SA_DARK: {
                float f = exp2f((o->area == SA_LIGHT ? 1.3f : -1.6f) * k);
                r = al - (al - MIN(r, al)) * (f > 1 ? 1 / f : 1), g = al - (al - MIN(g, al)) * (f > 1 ? 1 / f : 1),
                c = al - (al - MIN(c, al)) * (f > 1 ? 1 / f : 1);
                if (f < 1) r *= f, g *= f, c *= f;
                v = (u32)al << 24 | (u32)CLAMP(r, 0, al) << 16 | (u32)CLAMP(g, 0, al) << 8 | (u32)CLAMP(c, 0, al);
                break;
            }
            case SA_COLOR:
            case SA_GREY: {
                float f = o->area == SA_GREY ? 1 - k : 1 + k * 1.2f;
                v = (u32)al << 24 | (u32)CLAMP((int)(L + (r - L) * f), 0, al) << 16 |
                    (u32)CLAMP((int)(L + (g - L) * f), 0, al) << 8 | (u32)CLAMP((int)(L + (c - L) * f), 0, al);
                break;
            }
            case SA_REDEYE: {
                int t = (g + c) / 2;
                if (r > t * 1.35f + 12) v = (u32)al << 24 | (u32)(t * .9f) << 16 | (u32)(g * .9f) << 8 | (u32)(c * .9f);
                break;
            }
            }
            *p = mixed(*p, v, in * clampf(o->alpha, 0, 1) * 256);
        }
    image_free(b);
}

// ---- measuring ------------------------------------------------------------------------------------
void st_hist(const struct image *m, u32 h[4][256]) {
    memset(h, 0, sizeof(u32) * 4 * 256);
    size_t n = (size_t)m->w * m->h, step = MAX(1, n / 400000);
    for (size_t i = 0; i < n; i += step) {
        u32 p = m->px[i];
        if (p >> 24 < 250) continue;
        h[0][light_of(p)]++, h[1][p >> 16 & 255]++, h[2][p >> 8 & 255]++, h[3][p & 255]++;
    }
}

void st_auto(const struct image *m, struct slook *l) {
    u32 h[4][256];
    st_hist(m, h);
    double n = 0, mean = 0, c[3] = { 0 }, sat = 0;
    for (int i = 0; i < 256; i++) n += h[0][i], mean += (double)i * h[0][i];
    if (!n) return;
    mean /= n * 255;
    int lo = 0, hi = 255;
    for (double s = 0; lo < 120 && (s += h[0][lo]) < n * .004; lo++) {}
    for (double s = 0; hi > 135 && (s += h[0][hi]) < n * .004; hi--) {}
    size_t all = (size_t)m->w * m->h, step = MAX(1, all / 200000);
    double k = 0;
    for (size_t i = 0; i < all; i += step) {
        u32 p = m->px[i];
        int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255, a = MAX(r, MAX(g, b)), z = MIN(r, MIN(g, b));
        if (p >> 24 < 250 || a < 20 || a > 245) continue;
        double w = 1 - (a - z) / 255.;  // grey things say more about the light
        c[0] += r * w, c[1] += g * w, c[2] += b * w, k += w, sat += (a - z) / (double)a;
    }
    float ex = clampf((.47f - mean) * 1.1f, -.35f, .45f);
    l->expo = fabsf(ex) < .02f ? 0 : ex;
    l->white = clampf((250 - hi) / 255.f * 2.2f, 0, .9f);
    l->black = clampf(-(lo - 6) / 255.f * 2.6f, -.9f, 0);
    l->contrast = clampf((190 - (hi - lo)) / 255.f, 0, .3f) + .04f;
    l->shadow = clampf((.42f - mean) * .9f, 0, .35f);
    l->high = -clampf((mean - .55f) * .9f, 0, .35f);
    if (k > 0) {
        double av = (c[0] + c[1] + c[2]) / 3;
        l->warm = clampf(-(c[0] - c[2]) / MAX(av, 1) * .8f, -.3f, .3f);
        l->tint = clampf((c[1] - (c[0] + c[2]) / 2) / MAX(av, 1) * 1.5f, -.25f, .25f);
        l->vibrance = clampf((.38f - sat / MAX(all / step, 1)) * .9f, 0, .35f);
    }
    l->clarity = .08f;
}
