// SPDX-License-Identifier: GPL-3.0-or-later
// Wallpapers, computed at the resolution of the screen: they take no space on the disk and are always sharp.
#include "aura.h"
#include <pthread.h>

typedef struct {
    float r, g, b;
} v3;

struct cx {
    int w, h;
    float asp;
    const struct look *l;
    float *ridge[8];
    int seed;
};

struct look {
    const char *name, *title;
    v3 (*fn)(const struct cx *, int, float, float);
    u32 c[6];
    float a, b;
    int seed;
};

static v3 col(u32 h) { return (v3){ (h >> 16 & 255) / 255.f, (h >> 8 & 255) / 255.f, (h & 255) / 255.f }; }

static v3 mixv(v3 a, v3 b, float t) {
    return (v3){ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

static v3 addv(v3 a, v3 b, float k) { return (v3){ a.r + b.r * k, a.g + b.g * k, a.b + b.b * k }; }
static v3 mulv(v3 a, float k) { return (v3){ a.r * k, a.g * k, a.b * k }; }

static float hash(int x, int y) {
    u32 h = (u32)x * 374761393u + (u32)y * 668265263u;
    h = (h ^ h >> 13) * 1274126177u;
    return ((h ^ h >> 16) & 0xFFFFFF) / 16777215.f;
}

static float noise(float x, float y) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi, u = fx * fx * fx * (fx * (fx * 6 - 15) + 10),
          v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    return lerpf(lerpf(hash(xi, yi), hash(xi + 1, yi), u), lerpf(hash(xi, yi + 1), hash(xi + 1, yi + 1), u), v);
}

static float fbm(float x, float y, int n) {
    float s = 0, a = 0.5f;
    for (int i = 0; i < n; i++) {
        s += a * noise(x, y);
        x = x * 2.03f + 17.3f;
        y = y * 2.03f + 9.1f;
        a *= 0.5f;
    }
    return s / (1 - powf(0.5f, n));
}

static float ss(float a, float b, float x) { return smooth((x - a) / (b - a)); }

static float g2(float x, float y, float cx, float cy, float s) {
    float dx = x - cx, dy = y - cy;
    return expf(-(dx * dx + dy * dy) / (s * s));
}

static v3 stars(const struct cx *c, float x, float y, float amount) {
    float s = 0;
    for (int k = 0; k < 2; k++) {
        float n = k ? 210 : 90;
        int i = (int)floorf(x * n), j = (int)floorf(y * n);
        if (hash(i + 31 * k + c->seed, j) > 1 - amount) {
            float px = (i + 0.2f + 0.6f * hash(i, j + 7)) / n, py = (j + 0.2f + 0.6f * hash(i + 3, j)) / n,
                  d = hypotf(x - px, y - py) * c->h, r = k ? 0.7f : 1.3f;
            s += clampf(1.2f - d / r, 0, 1) * (0.35f + 0.65f * hash(i + 11, j + 5));
        }
    }
    return (v3){ s * 0.95f, s * 0.97f, s };
}

// Soft blobs of colour that flow into each other.
static v3 f_mesh(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float a = c->asp, q = c->l->seed, wx = x + 0.28f * (fbm(x * 1.1f + q, y * 1.1f, 3) - 0.5f),
          wy = y + 0.34f * (fbm(x * 1.1f + 40 + q, y * 1.1f + 7, 3) - 0.5f);
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1, wy));
    v = mixv(v, col(k[2]), 0.95f * g2(wx, wy, a * (0.16f + 0.1f * sinf(q)), 0.18f, 0.55f));
    v = mixv(v, col(k[3]), 0.95f * g2(wx, wy, a * 0.82f, 0.30f + 0.1f * cosf(q), 0.52f));
    v = mixv(v, col(k[4]), 0.95f * g2(wx, wy, a * (0.42f + 0.12f * cosf(q * 2)), 0.98f, 0.52f));
    v = mixv(v, col(k[5]), 0.85f * g2(wx, wy, a * 1.02f, 1.02f, 0.46f));
    float r = sinf((wx * 1.7f + wy * 2.6f + fbm(x * 0.9f, y * 0.9f + q, 2) * 2.2f) * 3.4f);
    return addv(v, (v3){ 1, 1, 1 }, 0.035f * r * r * r);
}

static float ridge(float x, float rough, int seed) { return fbm(x * rough + seed * 13.7f, seed * 3.1f, 6); }

// Northern lights above mountains and a lake.
static v3 f_aurora(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    float hz = 0.76f, yy = y > hz ? 2 * hz - y : y;
    bool water = y > hz;
    if (water) {
        x += 0.006f * sinf(y * 260 + 6 * noise(x * 9, y * 40));
        yy = hz - (y - hz) * 1.5f;
    }
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, hz, yy));
    v = addv(v, stars(c, x, yy, 0.022f), clampf(1 - yy / hz, 0, 1));
    v3 l = { 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
        float base = 0.60f - i * 0.115f + 0.16f * (fbm(x * 0.85f + i * 7.3f, i * 5.f, 3) - 0.5f) +
            0.05f * sinf(x * 2.1f + i * 2),
              d = base - yy;
        if (d < -0.03f) continue;
        float fold = fbm(x * 9 + 3 * fbm(x * 2 + i, 1, 2) + i * 19, 2.5f, 3),
              ray = 0.35f + 0.65f * powf(noise(x * 60 + i * 50 + 5 * fold, i * 9), 1.4f),
              up = expf(-MAX(d, 0) * (4.2f + 3 * fold)) * ss(-0.03f, 0.012f, d),
              m = up * ray * (0.35f + 0.9f * fold) * (0.9f - 0.16f * i);
        l = addv(l, mixv(col(k[2]), col(k[3 + (i & 1)]), ss(0.02f, 0.34f, d)), m);
    }
    v = addv(v, l, 0.92f);
    float rh = c->ridge[0][px], r2 = c->ridge[1][px], m1 = hz - 0.055f - 0.20f * rh, m2 = hz - 0.012f - 0.115f * r2,
          e = 1.6f / c->h;
    v3 far = mixv(col(k[5]), col(k[1]), 0.45f), near = mulv(col(k[5]), 0.6f);
    far = addv(far, col(k[2]), 0.05f);
    v = mixv(v, far, ss(m1 - e, m1 + e, yy));
    v = mixv(v, near, ss(m2 - e, m2 + e, yy));
    if (water) v = mixv(mulv(v, 1 - 0.38f * ss(hz, hz + 0.05f, y)), col(k[0]), 0.60f * ss(hz, 1.1f, y));
    // haze above the shore, on both sides of it
    return addv(v, col(k[2]), 0.10f * expf(-fabsf(y - hz) * (water ? 22 : 40)));
}

// Mountain ranges fading into the haze.
static v3 f_ranges(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 0.72f, y));
    float sx = c->asp * c->l->a, sy = 0.36f, d = hypotf(x - sx, y - sy);
    v = mixv(v, col(k[2]), 0.9f * expf(-d * d * 9));
    if (c->l->b > 0) v = mixv(v, mixv(col(k[2]), (v3){ 1, 1, 1 }, 0.72f), ss(0.071f, 0.068f, d));
    float e = 1.3f / c->h;
    for (int i = 0; i < 6; i++) {
        float h = 0.42f + i * 0.095f - (0.25f - i * 0.018f) * (c->ridge[i][px] - 0.32f), t = i / 5.f;
        v3 m = mixv(col(k[3]), col(k[4]), t);
        m = mixv(m, col(k[1]), (1 - t) * 0.45f);
        float into = ss(h - e, h + e, y);
        if (into > 0) {
            m = mixv(m, mixv(col(k[1]), col(k[2]), 0.3f), clampf((y - h) * 3.2f, 0, 1) * 0.42f * (1.1f - t));
            v = mixv(v, m, into);
        }
    }
    return v;
}

// Fog and firs.
static float fir(float x, float n, int seed) {
    float p = x * n;
    int i = (int)floorf(p);
    float b = 0;
    for (int j = i - 1; j <= i + 1; j++) {
        float cx = j + 0.5f + 0.5f * (hash(j, seed) - 0.5f), hh = 0.45f + 0.55f * hash(j, seed + 9), d = fabsf(p - cx),
              w = 0.52f, t = hh * (1 - d / w);
        if (t > 0) {
            float saw = 0.13f * fabsf(sinf(t * 21 + hash(j, 3) * 6));
            b = MAX(b, hh * clampf(1 - (d + saw * (d / w)) / w, 0, 1));
        }
    }
    return b;
}

static v3 f_forest(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 0.75f, y));
    v = mixv(v, col(k[2]), 0.75f * g2(x, y, c->asp * 0.7f, 0.24f, 0.34f));
    float e = 1.2f / c->h;
    for (int i = 0; i < 5; i++) {
        float t = i / 4.f,
              h = 0.46f + i * 0.125f - 0.2f * (c->ridge[i][px] - 0.35f) -
            (0.05f + 0.085f * t) * fir(x, 46 - i * 8, i * 17 + 3);
        v3 m = mixv(col(k[3]), col(k[4]), powf(t, 0.8f));
        float into = ss(h - e, h + e, y), fog = fbm(x * 1.6f + i * 9, y * 5 + i, 4);
        if (into > 0)
            v = mixv(v, mixv(m, col(k[1]), (1 - t) * 0.42f * clampf((y - h) * 5, 0, 1) + 0.18f * (1 - t) * fog), into);
    }
    return v;
}

// Wide ribbons, lit from above.
static v3 f_waves(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float q = c->l->seed, u = x / c->asp;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1, y + 0.2f * u));
    int n = 7;
    for (int i = 0; i < n; i++) {
        float t = (float)i / (n - 1),
              h = 0.14f + 0.80f * t +
            (0.13f - 0.03f * t) * sinf(u * (3.1f + 0.7f * sinf(i * 1.7f + q)) + i * 1.15f + q) +
            0.05f * sinf(u * 7.3f + i * 2.3f + q * 2),
              d = y - h;
        if (d < -0.10f) continue;
        if (d < 0) v = mulv(v, 1 - 0.17f * expf(d * 36));
        if (d < -0.002f) continue;
        v3 a = mixv(col(k[2]), col(k[3]), t), b = mixv(col(k[4]), col(k[5]), t),
           m = mixv(a, b, clampf(d * 3.4f + 0.35f * u, 0, 1));
        m = addv(m, (v3){ 1, 1, 1 }, 0.16f * expf(-d * 60));
        v = mixv(v, m, ss(-0.0012f, 0.0012f, d));
    }
    return v;
}

static v3 f_dunes(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 0.6f, y));
    float d = hypotf(x - c->asp * 0.68f, y - 0.30f);
    v = mixv(v, col(k[2]), 0.85f * expf(-d * d * 14));
    v = mixv(v, mixv(col(k[2]), (v3){ 1, 1, 1 }, 0.6f), ss(0.052f, 0.049f, d));
    float e = 1.2f / c->h, u = x / c->asp;
    (void)px;
    for (int i = 0; i < 5; i++) {
        float t = i / 4.f, f = 1.4f + i * 0.35f, ph = i * 2.1f + c->l->seed, s = u * f * 3.1f + ph,
              h = 0.50f + i * 0.115f - 0.085f * (sinf(s) + 0.35f * sinf(s * 2 + 1)),
              slope = cosf(s) + 0.7f * cosf(s * 2 + 1), in = ss(h - e, h + e, y);
        if (in <= 0) continue;
        float lit = ss(-0.5f, 0.6f, slope - 2.2f * (y - h)),
              rip = 0.03f * sinf((y * 210 + 9 * noise(x * 5, y * 8 + i)) * (1.5f - 0.6f * t)) * t;
        v3 m = mixv(col(k[4]), col(k[3]), lit);
        m = mixv(m, col(k[1]), (1 - t) * 0.42f);
        v = mixv(v, addv(m, (v3){ 1, 0.9f, 0.7f }, rip), in);
    }
    return v;
}

static v3 f_planet(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1.3f, x / c->asp + y));
    v = addv(v, stars(c, x, y, 0.03f), 1);
    float neb = fbm(x * 1.8f + 4, y * 1.8f, 5), n2 = fbm(x * 2.5f + 20, y * 2.5f + 3, 4);
    v = addv(v, col(k[2]), 0.55f * powf(clampf(neb * 1.5f - 0.42f, 0, 1), 2));
    v = addv(v, col(k[3]), 0.45f * powf(clampf(n2 * 1.5f - 0.45f, 0, 1), 2));
    float cx = c->asp * 0.5f, cy = 1.62f, R0 = 0.98f, d = hypotf(x - cx, y - cy), rim = d - R0;
    if (rim > 0) v = addv(v, col(k[4]), 0.95f * expf(-rim * 22) + 0.35f * expf(-rim * 6));
    float in = ss(0.0015f, -0.0015f, rim);
    if (in > 0) {
        float nx = (x - cx) / R0, ny = (y - cy) / R0, nz = sqrtf(MAX(0, 1 - nx * nx - ny * ny)),
              tex = fbm(nx * 5 / (nz + 0.35f) + 9, ny * 5 / (nz + 0.35f), 5),
              light = clampf(-ny * 0.9f + nx * 0.25f - 0.30f, 0, 1);
        v3 m = mixv(mulv(col(k[5]), 0.30f), col(k[5]), tex * 1.2f);
        m = mulv(m, 0.10f + 1.15f * light);
        m = addv(m, col(k[4]), 0.9f * powf(1 - nz, 5) + 0.10f * light);
        v = mixv(v, m, in);
    }
    float mx = c->asp * 0.79f, my = 0.27f, md = hypotf(x - mx, y - my), mr = 0.048f;
    if (md < mr + 0.004f) {
        float a = (x - mx) / mr, b = (y - my) / mr, z = sqrtf(MAX(0, 1 - a * a - b * b)),
              l = clampf(-a * 0.5f + b * 0.55f + z * 0.55f, 0, 1);
        v = mixv(v, mulv(mixv(col(0xC9D2E6), col(0x8D98B5), fbm(a * 3 + 5, b * 3, 4)), 0.08f + l),
            ss(mr + 0.0012f, mr - 0.0012f, md));
    }
    return v;
}

static v3 f_neon(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float hz = 0.60f, cx = c->asp / 2;
    v3 v = y < hz ? mixv(col(k[0]), col(k[1]), ss(0, hz, y)) : mixv(mulv(col(k[1]), 0.35f), col(k[0]), ss(hz, 1, y));
    if (y < hz) {
        v = addv(v, stars(c, x, y, 0.018f), 1 - y / hz);
        float d = hypotf(x - cx, y - 0.40f), r = 0.215f;
        if (d < r + 0.002f) {
            float gap = y > 0.36f ? ss(-0.08f, 0.10f, sinf((y - 0.36f) * 160) + 0.95f - (y - 0.36f) * 8.f) : 1;
            v = mixv(v, mixv(col(k[2]), col(k[3]), ss(0.40f - r, 0.40f + r, y)), gap * ss(r + 0.0015f, r - 0.0015f, d));
        }
        v = addv(v, col(k[3]), 0.38f * expf(-MAX(0, d - r) * 9));
        float h =
            hz - 0.13f * fabsf(noise(x * 7 + 3, 1) + 0.5f * noise(x * 17, 5) - 0.55f) * ss(0.26f, 0.8f, fabsf(x - cx));
        v = mixv(v, mulv(col(k[0]), 0.55f), ss(h - 0.0012f, h + 0.0012f, y));
        v = addv(v, col(k[4]), 0.75f * expf(-fabsf(y - h) * 420) * ss(0.24f, 0.42f, fabsf(x - cx)));
    } else {
        float z = 0.055f / (y - hz + 0.004f), gx = (x - cx) * z * 9, gz = z * 6, wx = 0.018f * z * 9 * 0.55f + 0.02f,
              wz = 0.045f * z + 0.015f, lx = fabsf(gx - roundf(gx)), lz = fabsf(gz - roundf(gz)),
              fade = expf(-z * 0.55f);
        v = addv(v, col(k[4]),
            fade * (0.95f * expf(-lx * lx / (wx * wx * 0.35f)) + 0.95f * expf(-lz * lz / (wz * wz * 2.4f))));
        v = addv(v, col(k[3]), 0.55f * expf(-(y - hz) * 24));
    }
    return v;
}

static v3 f_contour(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float n = fbm(x * 1.25f + c->l->seed, y * 1.25f, 4) * c->l->a, f = n - floorf(n),
          hx = fbm((x + 0.0012f) * 1.25f + c->l->seed, y * 1.25f, 4) * c->l->a - n,
          hy = fbm(x * 1.25f + c->l->seed, (y + 0.0012f) * 1.25f, 4) * c->l->a - n,
          g = hypotf(hx, hy) / 0.0012f / c->h + 1e-4f, d = MIN(f, 1 - f) / g;
    int lv = (int)floorf(n + 0.5f);
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1.4f, x / c->asp * 0.7f + y * 0.7f));
    v = mixv(v, col(k[2]), 0.10f * (n / c->l->a));
    float w = lv % 4 ? 0.65f : 1.25f;
    return mixv(v, col(k[lv % 4 ? 3 : 4]), clampf(w + 0.5f - d, 0, 1) * (lv % 4 ? 0.42f : 0.75f));
}

static v3 f_facets(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float n = 7, gx = x * n, gy = y * n;
    int i0 = (int)floorf(gx), j0 = (int)floorf(gy);
    float best = 9, second = 9;
    int bi = 0, bj = 0;
    for (int j = j0 - 1; j <= j0 + 1; j++)
        for (int i = i0 - 1; i <= i0 + 1; i++) {
            float cx = i + 0.5f + 0.85f * (hash(i, j + c->l->seed) - 0.5f),
                  cy = j + 0.5f + 0.85f * (hash(i + 77, j) - 0.5f), d = hypotf(gx - cx, gy - cy);
            if (d < best) {
                second = best;
                best = d;
                bi = i;
                bj = j;
            } else if (d < second) second = d;
        }
    float t = clampf((bi / n / c->asp) * 0.6f + (bj / n) * 0.55f + 0.18f * (hash(bi, bj + 50) - 0.5f), 0, 1);
    v3 v = t < 0.5f ? mixv(col(k[0]), col(k[1]), t * 2) : mixv(col(k[1]), col(k[2]), t * 2 - 1);
    float sh = 0.86f + 0.30f * hash(bi + 9, bj);
    v = mulv(v, sh + 0.10f * (0.5f - best));
    return addv(v, col(k[3]), 0.16f * expf(-(second - best) * 26));
}

static v3 f_bokeh(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1.5f, x / c->asp + y));
    v = addv(v, col(k[2]), 0.12f * fbm(x * 1.4f, y * 1.4f, 3));
    for (int i = 0; i < 46; i++) {
        float cx = c->asp * hash(i, 1), cy = 0.1f + 0.95f * powf(hash(i, 2), 0.7f),
              r = 0.018f + 0.075f * powf(hash(i, 3), 2), d = hypotf(x - cx, y - cy);
        if (d > r * 1.15f) continue;
        float in = ss(r, r * 0.94f, d), edge = 0.45f + 0.55f * ss(r * 0.6f, r, d);
        v = addv(v, col(k[2 + i % 4]), in * edge * (0.10f + 0.26f * hash(i, 4)));
    }
    return v;
}

static v3 f_mark(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float a = c->asp;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1, y));
    v = mixv(v, col(k[2]), 0.62f * g2(x, y, a * 0.5f - 0.18f, 0.46f, 0.46f));
    return mixv(v, col(k[3]), 0.55f * g2(x, y, a * 0.5f + 0.24f, 0.60f, 0.40f));
}

static v3 f_plain(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1, y));
    return c->l->a > 0 ? mulv(v,
                             1 + c->l->a * (fbm(x * 60, y * 60, 3) - 0.5f) +
                                 c->l->a * 0.5f * (hash((int)(x * 1500), (int)(y * 1500)) - 0.5f))
                       : v;
}

// Sun or moon above the sea, with its path on the water. a: where it stands, b: its size (< 0: high up, at night)
static v3 f_sea(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    bool night = c->l->b < 0;
    float hz = 0.63f, r = fabsf(c->l->b), sx = c->asp * c->l->a, sy = night ? 0.25f : hz - r * 0.55f,
          yy = y > hz ? hz - (y - hz) * 1.25f : y, d = hypotf(x - sx, yy - sy), t = (y - hz) / (1 - hz);
    v3 v = mixv(col(k[0]), col(k[1]), powf(clampf(yy / hz, 0, 1), 1.5f));
    if (night) v = addv(v, stars(c, x, yy, 0.02f), y < hz ? 1 - yy / hz : 0);
    v = mixv(v, col(k[2]), 0.80f * expf(-d * (night ? 5.5f : 3.1f)));
    float n = fbm(x * 1.5f + c->seed, yy * 8.5f + 0.7f * noise(x * 2.4f, 3), 5), lit = expf(-d * 2.2f);
    v3 cl = mixv(col(k[5]), col(k[2]), clampf(lit * 1.25f, 0, 1));
    v = mixv(v, cl, 0.82f * ss(0.50f, 0.74f, n) * ss(0, 0.16f, hz - yy) * (night ? 0.45f : 1));
    if (y <= hz) {
        v3 disc = mixv(col(k[2]), (v3){ 1, 1, 1 }, 0.62f);
        if (night) disc = mulv(disc, 0.84f + 0.2f * fbm(x * 26, y * 26, 3));
        return mixv(v, disc, ss(r + 0.0014f, r - 0.0014f, d));
    }
    float z = 0.05f / (t + 0.035f), w = noise(x * (16 + 30 * z), z * 150), w2 = noise(x * (50 + 60 * z) + 7, z * 330);
    v3 sea = mixv(col(k[3]), col(k[4]), ss(0, 1, t));
    v = mixv(v, sea, 0.46f + 0.34f * w);
    float wide = 0.045f + 0.20f * t + r * 0.55f, g = expf(-(x - sx) * (x - sx) / (wide * wide));
    v = addv(v, col(k[2]), g * (0.16f + 0.95f * ss(0.50f, 0.80f, 0.55f * w + 0.45f * w2)) * (1 - 0.45f * t));
    return addv(v, col(k[2]), 0.22f * expf(-(y - hz) * 70) * expf(-fabsf(x - sx) * 2.2f));
}

// A city at the water with light in its windows.
static v3 f_city(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float hz = 0.80f, yy = y, e = 1.1f / c->h;
    bool water = y > hz;
    if (water) {
        yy = hz - (y - hz) * 1.6f;
        x += 0.010f * (noise(x * 14, y * 190) - 0.5f) * (0.4f + (y - hz) * 14);
    }
    v3 v = mixv(col(k[0]), col(k[1]), powf(clampf(yy / hz, 0, 1), 1.7f));
    v = addv(v, stars(c, x, yy, 0.012f), clampf(0.8f - yy * 1.9f, 0, 1) * (k[0] < 0x404040 ? 1 : 0.1f));
    v = mixv(v, col(k[5]), 0.34f * ss(0.52f, 0.80f, fbm(x * 1.2f + c->seed, yy * 5, 4)) * (1 - yy));
    for (int i = 0; i < 4; i++) {
        float n = 15 - i * 2.2f, q = x * n + i * 5.3f, f = q - floorf(q), t = i / 3.f;
        int b = (int)floorf(q), s = c->seed + i * 57;
        float tall = powf(hash(b, s), 1.8f), hh = (0.12f + 0.40f * tall) * (1 - 0.16f * i),
              wd = 0.60f + 0.40f * hash(b, s + 1), u = f / wd, top = hz - hh;
        int kind = (int)(hash(b, s + 2) * 5);
        if (u > 1) {
            top = hz - 0.055f - 0.03f * hash(b, s + 7);
            kind = 0;
        } else if (kind == 1) top += u < 0.3f || u > 0.7f ? 0.035f : 0;    // steps
        else if (kind == 2) top += fabsf(u - 0.5f) * 0.075f;               // a roof
        else if (kind == 3) top -= fabsf(u - 0.5f) < 0.022f ? 0.055f : 0;  // a mast
        float in = ss(top - e, top + e, yy);
        if (in <= 0) continue;
        v3 m = mixv(col(k[3]), col(k[4]), t);
        m = mixv(m, col(k[1]), (1 - t) * 0.42f + 0.16f * ss(top, hz, yy) * (1 - t));
        if (u <= 1 && yy > top + 0.012f) {
            float cw = 0.0085f + 0.0022f * i, wx = f / n / cw, wy = (yy - top) / (cw * 1.35f), gx = wx - floorf(wx),
                  gy = wy - floorf(wy);
            float on = hash((int)wx + b * 31, (int)wy + s);
            if (gx > 0.24f && gx < 0.78f && gy > 0.26f && gy < 0.76f && f > 0.03f && u < 0.97f)
                m = on > 0.60f - 0.12f * t ? mixv(m, hash((int)wy, b + s) > 0.82f ? col(k[5]) : col(k[2]),
                                                 0.40f + 0.60f * hash((int)wx, (int)wy + b))
                                           : mulv(m, 1.22f);
        }
        v = mixv(v, m, in);
    }
    v = addv(v, col(k[2]), 0.26f * expf(-fabsf(yy - hz) * 15));
    if (water) v = mixv(mulv(v, 0.80f - 0.8f * (y - hz)), mulv(col(k[0]), 0.7f), 0.30f + 0.9f * (y - hz));
    return v;
}

// A sea of clouds, seen from above.
static v3 f_clouds(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 0.58f, y));
    float sx = c->asp * c->l->a, d = hypotf(x - sx, y - 0.33f);
    v = mixv(v, col(k[2]), 0.9f * expf(-d * 4.2f));
    v = mixv(v, mixv(col(k[2]), (v3){ 1, 1, 1 }, 0.8f), ss(0.047f, 0.043f, d));
    float hi = fbm(x * 0.9f + 3, y * 7 + c->seed, 5);
    v = mixv(v, mixv(col(k[2]), (v3){ 1, 1, 1 }, 0.35f), 0.42f * ss(0.52f, 0.82f, hi) * ss(0.5f, 0.15f, y));
    float pk = 0.62f - 0.30f * MAX(0, c->ridge[2][px] - 0.40f) * 2.0f, e = 1.3f / c->h;  // peaks that stand out of it
    v = mixv(v, mixv(col(k[5]), col(k[1]), 0.30f), ss(pk - e, pk + e, y));
    for (int i = 0; i < 6; i++) {
        float t = i / 5.f, f = 3.4f - 1.9f * t, big = fbm(x * f * 0.55f + i * 11.3f + c->seed, i * 3.7f, 3),
              puff = fabsf(noise(x * f * 3 + i * 9, 2.f + i) - 0.5f) * 0.050f +
            fabsf(noise(x * f * 7 + i * 5, 9.f + i) - 0.5f) * 0.024f,
              h = 0.565f + 0.092f * i - (0.17f + 0.05f * t) * (big - 0.42f) - puff * (0.5f + t), dy = y - h;
        if (dy < -0.004f) continue;
        float in = ss(-0.004f, 0.008f + 0.010f * t, dy), sh = fbm(x * f * 1.7f + i * 4, y * f * 3.4f + i, 4),
              lum = clampf(1 - dy * 5.2f + (sh - 0.5f) * 1.25f, 0, 1);
        v3 m = mixv(col(k[4]), col(k[3]), lum);
        m = mixv(m, col(k[2]), 0.34f * expf(-fabsf(x - sx) * 1.6f) * lum);
        m = mixv(m, col(k[1]), (1 - t) * 0.40f);
        v = mixv(v, m, in * 0.96f);
    }
    return v;
}

// Stone with veins of metal.
static v3 f_marble(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float s = c->seed, a = x * 0.95f, b = y * 0.95f + 0.35f * x, q = fbm(a + s, b, 4),
          r = fbm(a * 1.1f + 2.6f * q + 1.7f, b * 1.1f + 2.2f * q + 9.2f + s, 5),
          f = fbm(a * 1.3f + 2.4f * r, b * 1.3f + 1.9f * r + 3, 5);
    v3 v = mixv(col(k[0]), col(k[1]), ss(0.28f, 0.72f, f));
    v = mixv(v, col(k[2]), 0.72f * ss(0.45f, 0.78f, q + 0.35f * (r - 0.5f)));
    float w1 = fabsf(r - 0.50f), w2 = fabsf(f - 0.47f), v1 = expf(-w1 * w1 * 32000 * (0.35f + q)),
          v2 = expf(-w2 * w2 * 52000), soft = expf(-w1 * w1 * 900);
    v = mixv(v, col(k[4]), 0.22f * soft * c->l->a);
    v3 gold = mixv(col(k[3]), (v3){ 1, 1, 1 }, 0.45f * noise(x * 90, y * 90) * noise(x * 7, y * 7));
    v = mixv(v, gold, 0.92f * v1 * ss(0.30f, 0.55f, noise(x * 2.2f + 5, y * 2.2f)));
    return mixv(v, gold, 0.55f * v2 * ss(0.45f, 0.70f, noise(x * 1.7f, y * 1.7f + 8)));
}

// Cubes, piled up without an end.
static v3 f_cubes(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float n = c->l->a, qx = x * n, qy = y * n, sy = 1.7320508f, ax = qx - floorf(qx) - 0.5f,
          ay = qy - floorf(qy / sy) * sy - sy / 2, bx = qx - 0.5f - floorf(qx - 0.5f) - 0.5f,
          by = qy - sy / 2 - floorf((qy - sy / 2) / sy) * sy - sy / 2;
    bool first = ax * ax + ay * ay < bx * bx + by * by;
    float gx = first ? ax : bx, gy = first ? ay : by;
    int ix = (int)roundf((qx - gx) * 2), iy = (int)roundf((qy - gy) * 2 / sy);
    float an = atan2f(-gy, gx) * 57.29578f, h = hash(ix, iy + c->seed), e = 1.6f * n / c->h;
    int side = an > 30 && an < 150 ? 0 : an >= -90 && an <= 30 ? 2 : 1;
    float t = clampf((qx - gx) / n / c->asp * 0.62f + (qy - gy) / n * 0.50f + 0.20f * (h - 0.5f), 0, 1);
    v3 v = t < 0.5f ? mixv(col(k[0]), col(k[1]), t * 2) : mixv(col(k[1]), col(k[2]), t * 2 - 1);
    v = side == 0 ? mixv(v, (v3){ 1, 1, 1 }, 0.20f + 0.14f * h) : mulv(v, side == 1 ? 0.86f : 0.62f);
    if (h > 0.90f && !side) v = mixv(v, col(k[3]), 0.75f);
    float r = hypotf(gx, gy);
    v = mulv(v, 1 - 0.18f * r * (side ? 1 : 0.3f));
    // the edges of the cube
    float l1 = fabsf(gx) + (gy < 0 ? 9 : 0), l2 = fabsf(gx * 0.5f + gy * 0.8660254f) + (gx < 0 ? 9 : 0),
          l3 = fabsf(-gx * 0.5f + gy * 0.8660254f) + (gx > 0 ? 9 : 0), l = MIN(l1, MIN(l2, l3));
    return mixv(v, (v3){ 1, 1, 1 }, 0.30f * ss(e, 0, l));
}

// An ornament as it is laid in front of the door on feast days.
static v3 f_rangoli(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float z = 1.24f, dx = (x - c->asp * c->l->a) * z, dy = (y - 0.5f) * z, d = hypotf(dx, dy), th = atan2f(dy, dx),
          e = 1.3f * z / c->h;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0.15f, 1.15f, d));
    v = mulv(v, 1 + 0.05f * (fbm(x * 40, y * 40, 3) - 0.5f));
    for (int i = 9; i >= 0; i--) {
        float R0 = 0.055f + 0.0435f * i + 0.0016f * i * i;
        int n = i < 2 ? 8 : i < 5 ? 16 : i < 8 ? 24 : 32;
        float s = th * n / 2 + (i & 1 ? 1.5707963f : 0), a = fabsf(cosf(s)), up;
        switch (i % 4) {
        case 0: up = powf(a, 0.55f) * 0.052f; break;        // round petals
        case 1: up = (1 - fabsf(sinf(s))) * 0.062f; break;  // pointed ones
        case 2: up = a > 0.62f ? 0.030f * sqrtf((a - 0.62f) / 0.38f) : 0; break;
        default: up = 0.008f; break;
        }
        float edge = R0 + up, in = ss(e, -e, d - edge);
        if (in <= 0) continue;
        v3 m = col(k[2 + i % 4]);
        float deep = clampf((edge - d) / 0.06f, 0, 1);
        m = mulv(mixv(m, (v3){ 1, 1, 1 }, 0.20f * (1 - deep)), 1 - 0.20f * deep);
        // a second, smaller petal in every petal, and the line around it
        float in2 = R0 + up * 0.52f - 0.012f;
        m = mixv(m, col(k[2 + (i + 1) % 4]), 0.80f * ss(e, -e, d - in2) * (up > 0.012f ? 1 : 0));
        m = mixv(m, (v3){ 1, 0.97f, 0.88f }, 0.92f * ss(0.0022f, 0.0008f, fabsf(d - edge + 0.0022f)));
        v = mixv(v, m, in);
        if (i % 4 == 3) {  // pearls
            float q = th * n / 6.2831853f, ff = (q - floorf(q) - 0.5f) * 6.2831853f / n * (R0 - 0.004f),
                  dd = hypotf(ff, d - R0 + 0.006f);
            v = mixv(v, (v3){ 1, 0.98f, 0.92f }, ss(0.0052f, 0.0040f, dd));
        }
    }
    // single drops all around
    for (int i = 0; i < 2; i++) {
        float R1 = 0.665f + 0.075f * i, n = 32, q = th * n / 6.2831853f + (i ? 0.5f : 0),
              ff = (q - floorf(q) - 0.5f) * 6.2831853f / n * R1;
        v = mixv(v, col(k[2 + (i ? 1 : 3)]),
            0.9f * ss(0.0125f - 0.004f * i, 0.0110f - 0.004f * i, hypotf(ff, (d - R1) * 0.55f)));
    }
    return v;
}

// Sheets of paper with a hole, one behind the other.
static v3 f_cut(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float dx = (x - c->asp * 0.52f) / c->asp * 1.62f, dy = (y - 0.50f) * 1.12f, d = hypotf(dx, dy), th = atan2f(dy, dx),
          cs = cosf(th), sn = sinf(th), before = 9;
    enum { N = 8 };
    for (int i = 0; i < N; i++) {
        float t = (float)i / (N - 1),
              R0 = 0.86f - 0.72f * powf(t, 0.86f) +
            (0.34f - 0.20f * t) * (fbm(cs * 1.25f + c->seed + i * 0.37f, sn * 1.25f + i * 0.61f + 5, 3) - 0.5f);
        if (d > R0) {
            v3 v = t < 0.5f ? mixv(col(k[0]), col(k[1]), t * 2) : mixv(col(k[1]), col(k[2]), t * 2 - 1);
            v = mulv(v, 1 - 0.52f * expf(-(before - d - 0.012f * (sn - cs)) * 17));
            v = addv(v, (v3){ 1, 1, 1 }, 0.10f * expf(-(d - R0) * 95));
            return mulv(v, 1 + 0.035f * (noise(x * 320, y * 320) - 0.5f));
        }
        before = R0;
    }
    v3 v = mixv(col(k[4]), col(k[3]), ss(0, 0.32f, d + 0.12f * dy));
    return mulv(v, 1 - 0.45f * expf(-(before - d) * 17) * ss(0.02f, 0.16f, d));
}

// Ribbons that find their way over a grid of squares.
static v3 f_weave(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    float n = c->l->a, qx = x * n, qy = y * n, fx = qx - floorf(qx), fy = qy - floorf(qy), e = 1.4f * n / c->h;
    int i = (int)floorf(qx), j = (int)floorf(qy);
    if (hash(i, j + c->seed) > 0.5f) fx = 1 - fx;
    float r1 = hypotf(fx, fy), r2 = hypotf(1 - fx, 1 - fy);
    v3 v = mixv(col(k[0]), col(k[1]), ss(0, 1.4f, x / c->asp * 0.7f + y * 0.7f));
    float t = clampf(fbm(x * 0.55f + c->seed, y * 0.55f, 3) * 1.9f - 0.45f, 0, 1);
    v3 m = t < 0.5f ? mixv(col(k[2]), col(k[3]), t * 2) : mixv(col(k[3]), col(k[4]), t * 2 - 1);
    float d = MIN(fabsf(r1 - 0.5f), fabsf(r2 - 0.5f)), w = 0.27f;
    v = mulv(v, 1 - 0.50f * expf(-MAX(0, d - w) * 13));
    float round_ = sqrtf(MAX(0, 1 - d * d / (w * w)));
    v3 body = mulv(m, 0.62f + 0.42f * round_);
    body = mixv(body, (v3){ 1, 1, 1 }, 0.30f * powf(round_, 12) + 0.06f * (d > w * 0.62f && d < w * 0.70f));
    return mixv(v, body, ss(w + e / 2, w - e / 2, d));
}

// The Milky Way above a dark wood.
static v3 f_milky(const struct cx *c, int px, float x, float y) {
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0.1f, 0.95f, y));
    float u = (x - c->asp * 0.56f) * 0.55f + (y - 0.42f) * 0.835f,
          w = (x - c->asp * 0.56f) * 0.835f - (y - 0.42f) * 0.55f, n = fbm(u * 2.6f + 3, w * 3.4f + 1, 5),
          m = fbm(u * 3.1f + 21, w * 6.5f + 9, 5), wide = 0.155f + 0.10f * n, band = expf(-w * w / (wide * wide)),
          core = expf(-(u - 0.28f) * (u - 0.28f) * 5) * expf(-w * w * 62),
          dust = ss(0.44f, 0.72f, m) * expf(-w * w * 95);
    v = addv(v, col(k[3]), band * (0.16f + 0.42f * n));
    v = addv(v, col(k[2]), band * 0.40f * n * n + 0.42f * core);
    v = addv(v, col(k[4]), 0.20f * powf(clampf(fbm(u * 4 + 7, w * 4, 4) * 1.6f - 0.5f, 0, 1), 2) * band);
    v = mixv(v, mulv(col(k[0]), 0.75f), 0.74f * dust);
    v = addv(v, stars(c, x, y, 0.028f), 1);
    float s = 0;
    for (int q = 0; q < 2; q++) {  // the many small ones
        float g = q ? 520 : 330;
        int i = (int)floorf(x * g), j = (int)floorf(y * g);
        if (hash(i + 13 * q, j + 91) > 1 - 0.13f * band * (0.5f + n)) s += 0.20f + 0.50f * hash(i + 5, j + q);
    }
    v = addv(v, (v3){ 1, 0.96f, 0.92f }, s * (1 - 0.7f * dust));
    float mx = x - c->asp * 0.24f, my = y - 0.20f, al = mx * 0.90f + my * 0.436f, ac = fabsf(my * 0.90f - mx * 0.436f);
    if (al > 0 && al < 0.20f)
        v = addv(v, (v3){ 0.9f, 0.97f, 1 }, 0.95f * powf(al / 0.20f, 2) * expf(-ac * ac * 900000));
    v = addv(v, col(k[5]), 0.36f * expf(-MAX(0, 0.93f - y) * 7));
    float e = 1.2f / c->h;
    for (int i = 0; i < 2; i++) {
        float h = 0.90f + 0.055f * i - 0.10f * (c->ridge[i][px] - 0.35f) -
            (0.055f + 0.05f * i) * fir(x, 34 - 12 * i, 7 + i * 11);
        v = mixv(v, mulv(col(k[0]), i ? 0.30f : 0.85f), ss(h - e, h + e, y));
    }
    return v;
}

// Fireworks over the roofs.
static v3 f_fire(const struct cx *c, int px, float x, float y) {
    (void)px;
    const u32 *k = c->l->c;
    v3 v = mixv(col(k[0]), col(k[1]), ss(0.1f, 1, y));
    v = addv(v, stars(c, x, y, 0.010f), 0.8f);
    v = addv(v, col(k[1]), 0.35f * fbm(x * 2 + 4, y * 2.6f, 4));
    for (int i = 0; i < 9; i++) {
        float cx = c->asp * (0.10f + 0.80f * (i * 0.6180f - floorf(i * 0.6180f)) + 0.06f * hash(i, 5)),
              cy = 0.16f + 0.36f * hash(i, 11), R0 = 0.13f + 0.15f * hash(i, 3), dx = x - cx, dy = y - cy;
        dy -= 0.16f * (dx * dx + dy * dy) / R0;  // they already fall a little
        float d = hypotf(dx, dy);
        if (d > R0 * 1.25f) continue;
        int n = 26 + (int)(26 * hash(i, 8));
        float q = (atan2f(dy, dx) / 6.2831853f + 0.5f) * n + hash(i, 21), f = q - floorf(q) - 0.5f;
        int ray = (int)floorf(q) % n;
        float len = R0 * (0.70f + 0.42f * hash(ray, i + 40)), off = fabsf(f) * 6.2831853f / n * d, p = d / len;
        v3 m = col(k[2 + i % 4]);
        v = addv(v, m, 0.26f * expf(-d / R0 * 3.2f));
        if (p < 1.02f) {
            float th = 0.0011f + 0.0010f * p;
            v = addv(v, mixv(m, (v3){ 1, 1, 1 }, 0.55f * p),
                powf(p, 1.6f) * expf(-off * off / (th * th)) * (0.55f + 0.45f * noise(p * 26, ray + i * 9)));
        }
        float tip = hypotf(off, d - len);
        v = addv(v, mixv(m, (v3){ 1, 1, 1 }, 0.75f), 1.0f * expf(-tip * tip * 230000));
    }
    float e = 1.2f / c->h, q = x * 9, u = q - floorf(q);  // houses with a lamp at every window
    int b = (int)floorf(q);
    float hh = 0.075f + 0.065f * hash(b, 4), top = 1 - hh, roof = hash(b, 9) > 0.5f ? fabsf(u - 0.5f) * 0.060f : 0;
    if (hash(b, 6) > 0.7f) roof = -0.045f * sqrtf(MAX(0, 1 - 4 * (u - 0.5f) * (u - 0.5f))) + 0.02f;  // a dome
    v3 house = mulv(col(k[0]), 0.55f);
    house = addv(house, col(k[2]), 0.07f * expf(-(y - top) * 24));
    v = mixv(v, house, ss(top + roof - e, top + roof + e, y));
    float gx = q * 5 - floorf(q * 5) - 0.5f, gy = (y - top - 0.040f) / 0.034f;
    if (y > top + 0.026f && fabsf(gx) < 0.19f && fabsf(gy - floorf(gy) - 0.5f) < 0.24f && u > 0.06f && u < 0.94f &&
        hash((int)floorf(q * 5), (int)floorf(gy)) > 0.42f)
        v = mixv(v, col(k[2]), 0.92f);
    return v;
}

static const struct look LOOKS[] = {
    { "aurora", "Northern Lights", f_aurora, { 0x050716, 0x122046, 0x35F2B0, 0x7C5CFF, 0x2AA8FF, 0x070A18 }, 0, 0, 3 },
    { "daybreak", "Daybreak", f_waves, { 0xDCEBFF, 0xF6FAFF, 0xA9CBFF, 0x5B8DFF, 0xEAF3FF, 0x9CC3FF }, 0, 0, 1 },
    { "fjord", "Fjord", f_ranges, { 0x3A4A63, 0xB9CBDA, 0xE8EEF2, 0x7F9AB2, 0x1D2838 }, 0.30f, 0, 5 },
    { "neon", "Neon Horizon", f_neon, { 0x0B0620, 0x4A1266, 0xFFD25A, 0xFF2E88, 0x3DE0FF, 0 }, 0, 0, 2 },
    { "forest", "Misty Forest", f_forest, { 0x9FBBB0, 0xDDE9DF, 0xFFF6DC, 0x7FA595, 0x0E211B }, 0, 0, 8 },
    { "ember", "Ember", f_mesh, { 0x1A0A0C, 0x35100F, 0xFF7A2F, 0xB3202E, 0xFFB347, 0x5B1030 }, 0, 0, 2 },
    { "sakura", "Sakura", f_ranges, { 0xF7C6D9, 0xFFE9EE, 0xFFF7EC, 0xE8A3BF, 0x8A4A78 }, 0.62f, 1, 11 },
    { "lagoon", "Lagoon", f_waves, { 0xBFF3EE, 0xEFFDFB, 0x6FE0D8, 0x0E8FA0, 0xD5FBF4, 0x35C4C0 }, 0, 0, 4 },
    { "dunes", "Dunes", f_dunes, { 0xF4C48A, 0xFCE6C2, 0xFFF1C9, 0xF2A65A, 0xA9563A }, 0, 0, 1 },
    { "graphite", "Graphite", f_facets, { 0x16181D, 0x23262E, 0x3A3F4A, 0x9AA5B8 }, 0, 0, 4 },
    { "paper", "Paper", f_plain, { 0xF1ECE1, 0xE6DFD0 }, 0.05f, 0, 0 },
    { "planet", "Deep Space", f_planet, { 0x03040B, 0x0A1028, 0x3A2A8C, 0x0F5C8C, 0x4DA8FF, 0x2C6BB8 }, 0, 0, 7 },
    { "teal", "Teal", f_plain, { 0x018281, 0x016F6E }, 0, 0, 0 },
    { "black", "Black", f_plain, { 0x000000, 0x000000 }, 0, 0, 0 },
    { "nebula", "Nebula", f_mesh, { 0x0B0A24, 0x15113C, 0x7C5CFF, 0x1E90FF, 0xE048C8, 0x00C2D4 }, 0, 0, 5 },
    { "peach", "Peach", f_mesh, { 0xFFE3D3, 0xFFD0C2, 0xFF9E80, 0xFFD166, 0xF786AA, 0xFFB088 }, 0, 0, 3 },
    { "mint", "Mint", f_mesh, { 0xDDF7EA, 0xC6F1E3, 0x7FE3B5, 0x8FD3FF, 0xF6FFD9, 0x50C9B0 }, 0, 0, 7 },
    { "dusk", "Dusk", f_ranges, { 0x2B1B4D, 0xE8785A, 0xFFC27A, 0xA0507A, 0x160F2C }, 0.55f, 1, 21 },
    { "alps", "Alpine Morning", f_ranges, { 0x5C93D6, 0xCDE4F7, 0xFFF3DC, 0x86AFD9, 0x1C3B5E }, 0.74f, 1, 33 },
    { "silk", "Silk", f_waves, { 0x12081F, 0x23103D, 0x6A2BD9, 0x24104F, 0xD94FA8, 0x4B1C8C }, 0, 0, 6 },
    { "contour", "Contour Dark", f_contour, { 0x10141F, 0x171D2E, 0x4A78FF, 0x4A5A80, 0x7C9CFF }, 16, 0, 3 },
    { "contour-light", "Contour Light", f_contour, { 0xF4F1EA, 0xE7E2D6, 0xC9A66B, 0xB7A98C, 0x8C7651 }, 16, 0, 9 },
    { "facets", "Facets", f_facets, { 0x3B1E8F, 0x4A78FF, 0x00D4C6, 0xFFFFFF }, 0, 0, 1 },
    { "bokeh", "City Lights", f_bokeh, { 0x0A0D1C, 0x1B1230, 0xFFB45A, 0xFF5D7A, 0x5AA9FF, 0x9B7BFF }, 0, 0, 0 },
    { "vectra", "VectraOS Dark", f_mark, { 0x0A0B14, 0x0F1120, 0x5B3FE0, 0x0AA5B5 }, 0, 0, 0 },
    { "vectra-light", "VectraOS Light", f_mark, { 0xF5F6FC, 0xE9ECF7, 0xC3B6FF, 0xA9ECF0 }, 0, 0, 0 },
    { "sea", "Evening Sea", f_sea, { 0x2A2350, 0xF0885A, 0xFFC46B, 0x7A4A6A, 0x171A3A, 0x6A3A62 }, 0.62f, 0.074f, 3 },
    { "moonsea", "Moonlight", f_sea, { 0x060B1C, 0x24406E, 0xBFD6FF, 0x1C355E, 0x050A18, 0x3A5688 }, 0.70f, -0.052f,
        9 },
    { "city", "City at Night", f_city, { 0x070A1C, 0x3A2A66, 0xFFC765, 0x2B2A58, 0x080A18, 0x7FB2FF }, 0, 0, 4 },
    { "city-dawn", "City at Dawn", f_city, { 0x5B7FC4, 0xFFD2B0, 0xFFE3A6, 0x8E7FA8, 0x2C2F55, 0xF7A9A0 }, 0, 0, 12 },
    { "clouds", "Above the Clouds", f_clouds, { 0x2F6FC9, 0xCFE6FB, 0xFFF0CC, 0xFFFFFF, 0x9DB8DB, 0x5C7FB0 }, 0.30f, 0,
        2 },
    { "clouds-rose", "Rose Clouds", f_clouds, { 0x3B2A6B, 0xF6A6A8, 0xFFD9A0, 0xFFD3CF, 0x8A5A98, 0x5A3C78 }, 0.68f, 0,
        6 },
    { "marble", "White Marble", f_marble, { 0xF7F6F3, 0xE6E4E0, 0xCFCFD2, 0xB98B35, 0x8F949E }, 1, 0, 4 },
    { "ink", "Ink and Gold", f_marble, { 0x090C14, 0x16202F, 0x24344B, 0xE2B557, 0x3B5678 }, 1, 0, 11 },
    { "malachite", "Malachite", f_marble, { 0x05382F, 0x0B6B55, 0x23A27C, 0xE7D08A, 0x7FE0B8 }, 1, 0, 2 },
    { "cubes", "Cubes", f_cubes, { 0x5B3FE0, 0x2F8BFF, 0x19D3C5, 0xFFD166 }, 6, 0, 3 },
    { "cubes-dark", "Cubes at Night", f_cubes, { 0x171A26, 0x1F2434, 0x2B3147, 0x7C5CFF }, 8, 0, 5 },
    { "rangoli", "Rangoli", f_rangoli, { 0xFFF1DC, 0xF6D6B0, 0xD81E5B, 0xF59F00, 0x0E9F8E, 0x7B2CBF }, 0.5f, 0, 0 },
    { "mandala", "Midnight Mandala", f_rangoli, { 0x1B1446, 0x070615, 0x3B2FA8, 0x0FA3B1, 0xB5179E, 0x4361EE }, 0.5f, 0,
        0 },
    { "papercut", "Paper Cut", f_cut, { 0x0B2545, 0x13708A, 0x7FD6C2, 0xFFE8B0, 0xFFF9E6 }, 0, 0, 3 },
    { "canyon", "Paper Canyon", f_cut, { 0x5C1A33, 0xD1495B, 0xF9A66C, 0xFFE0A3, 0xFFF6DC }, 0, 0, 8 },
    { "weave", "Weave", f_weave, { 0x121528, 0x1D1636, 0xFF5D8F, 0x8B5CF6, 0x22D3EE }, 6.5f, 0, 7 },
    { "milkyway", "Milky Way", f_milky, { 0x04060F, 0x0D1A33, 0xFFC9A3, 0x6E86D9, 0xE05BA8, 0x2F8F86 }, 0, 0, 5 },
    { "festival", "Festival of Lights", f_fire, { 0x0A0820, 0x2B1548, 0xFFC247, 0xFF5D8F, 0x5CE1E6, 0xB388FF }, 0, 0,
        6 },
    { "hills", "Green Hills", f_dunes, { 0x5DB2EE, 0xDDF3FA, 0xFFF7D6, 0x9AD15B, 0x2C7D4B }, 0, 0, 4 },
    { "mars", "Red Planet", f_dunes, { 0x6B2A24, 0xE9A07A, 0xFFE2C2, 0xD9643A, 0x5A1E1C }, 0, 0, 9 },
};

const int nwallpapers = LEN(LOOKS);
const char *wallpaper_name(int i) { return LOOKS[i].name; }
const char *wallpaper_title(int i) { return LOOKS[i].title; }

struct job {
    const struct cx *c;
    struct image *m;
    int y0, y1;
};

static void *work(void *p) {
    struct job *j = p;
    const struct cx *c = j->c;
    for (int y = j->y0; y < j->y1; y++) {
        u32 *d = j->m->px + (size_t)y * c->w;
        for (int x = 0; x < c->w; x++) {
            v3 v = c->l->fn(c, x, (x + 0.5f) / c->h, (y + 0.5f) / c->h);
            float n = (hash(x, y) - 0.5f) * 1.6f;
            d[x] = 0xFF000000u | (u32)clampf(v.r * 255 + n + .5f, 0, 255) << 16 |
                (u32)clampf(v.g * 255 + n + .5f, 0, 255) << 8 | (u32)clampf(v.b * 255 + n + .5f, 0, 255);
        }
    }
    return NULL;
}

void wallpaper_draw(const char *name, struct image *m) {
#ifdef VX_HOST
    if (getenv("VX_PLAIN")) return;  // tests that don't look at pictures
#endif
    if (strchr(name, '/')) {  // a picture: fill the screen, cut what is too much
        size_t n;
        int iw = 0, ih = 0;
        const void *d = file_map(name, &n);
        struct image *i = NULL;
        float k = 1, w = 0, h = 0;
        if (d && image_size(d, n, &iw, &ih)) {
            k = P.wall_fit == 1 ? MIN((float)m->w / iw, (float)m->h / ih) : MAX((float)m->w / iw, (float)m->h / ih);
            w = iw * k, h = ih * k;
            i = P.wall_fit == 2 ? image_decode(d, n)
                                : image_decode_fit(d, n, MAX(1, (int)(w + 0.5f)), MAX(1, (int)(h + 0.5f)));
        }
        file_unmap(d, n);
        if (i) {
            struct canvas c = image_canvas(m, 1);
            clear(&c, RGB(0));
            struct image *s = i;  // only small pictures have to be made larger
            if (P.wall_fit != 2 && k > 1) s = image_scaled(i, MAX(1, (int)(w + 0.5f)), MAX(1, (int)(h + 0.5f)));
            if (P.wall_fit == 2)
                for (int y = 0; y < m->h; y += i->h)
                    for (int x = 0; x < m->w; x += i->w) blit(&c, i->px, i->w, i->h, i->w, x, y, 255);
            else if (s) blit(&c, s->px, s->w, s->h, s->w, (m->w - s->w) / 2, (m->h - s->h) / 2, 255);
            if (s != i) image_free(s);
            image_free(i);
            return;
        }
        name = "aurora";
    }
    int k = 0;
    while (k < LEN(LOOKS) && strcmp(LOOKS[k].name, name)) k++;
    struct cx c = { .w = m->w, .h = m->h, .asp = (float)m->w / m->h, .l = &LOOKS[k < LEN(LOOKS) ? k : 0] };
    c.seed = c.l->seed;
    float *mem = malloc(sizeof(float) * 8 * m->w);
    if (!mem) return;
    for (int i = 0; i < 8; i++) {
        c.ridge[i] = mem + (size_t)i * m->w;
        for (int x = 0; x < m->w; x++) c.ridge[i][x] = ridge((x + 0.5f) / m->h, 1.7f + i * 0.35f, c.seed + i * 5);
    }
    enum { N = 4 };
    pthread_t t[N];
    struct job j[N];
    bool on[N];
    int n = (long)m->w * m->h > 60000 ? N : 1;
    for (int i = 0; i < n; i++) {
        j[i] = (struct job){ &c, m, m->h * i / n, m->h * (i + 1) / n };
        on[i] = i + 1 < n && !pthread_create(&t[i], NULL, work, &j[i]);
        if (!on[i]) work(&j[i]);
    }
    for (int i = 0; i < n; i++)
        if (on[i]) pthread_join(t[i], NULL);
    if (c.l->fn == f_mark) {
        struct canvas cv = image_canvas(m, 1);
        float s = MIN(m->w, m->h) * 0.26f;
        bool dark = c.l->c[0] < 0x800000;
        logo(&cv, center(R(0, 0, m->w, m->h), s, s), dark ? 0x70FFFFFF : 0x806A54E0, dark ? 0xE8FFFFFF : 0xFF5B45D8);
    }
    free(mem);
}
