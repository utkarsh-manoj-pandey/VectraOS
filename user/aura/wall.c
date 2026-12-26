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
        struct image *i = image_load(name);
        if (i) {
            float k = P.wall_fit == 1 ? MIN((float)m->w / i->w, (float)m->h / i->h)
                                      : MAX((float)m->w / i->w, (float)m->h / i->h),
                  w = i->w * k, h = i->h * k;
            struct canvas c = image_canvas(m, 1);
            clear(&c, RGB(0));
            struct image *s =
                P.wall_fit == 2 ? NULL : image_scaled(i, MAX(1, (int)(w + 0.5f)), MAX(1, (int)(h + 0.5f)));
            if (P.wall_fit == 2)
                for (int y = 0; y < m->h; y += i->h)
                    for (int x = 0; x < m->w; x += i->w) blit(&c, i->px, i->w, i->h, i->w, x, y, 255);
            else if (s) blit(&c, s->px, s->w, s->h, s->w, (m->w - s->w) / 2, (m->h - s->h) / 2, 255);
            image_free(s);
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
